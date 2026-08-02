# SPDX-License-Identifier: Apache-2.0
"""Static checks of the build configuration.

T-CI-05   defconfigs are generated from the fragments, and no full .config
          is committed anywhere
T-CI-13   production U-Boot builds lock the environment, need signed FIT
          configurations and drop legacy images; debug builds are the only
          ones with the open fragment
T-HOST-31 fw_env.config matches the U-Boot environment offsets
          (the most common A/B bug, spec 6.5 gotchas)
          and the U-Boot environment keeps only the three writeable variables
"""
import os
import pathlib
import re
import subprocess

REPO = pathlib.Path(__file__).resolve().parents[2]
EXT = REPO / "br2-external"


def kconfig(path):
    vals = {}
    for line in path.read_text().splitlines():
        m = re.match(r"^(CONFIG_\w+)=(.*)$", line)
        if m:
            vals[m.group(1)] = m.group(2)
        m = re.match(r"^# (CONFIG_\w+) is not set$", line)
        if m:
            vals[m.group(1)] = "n"
    return vals


def defconfig_fragments(name):
    text = (EXT / "configs" / name).read_text()
    m = re.search(r'^BR2_TARGET_UBOOT_CONFIG_FRAGMENT_FILES="(.*)"$', text, re.M)
    return [pathlib.Path(p.replace("$(BR2_EXTERNAL_GATEWAY_PATH)", str(EXT))) for p in m.group(1).split()]


def test_defconfigs_are_fresh():
    r = subprocess.run(["sh", str(REPO / "tools/gen-defconfigs.sh"), "--check"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr


def test_no_full_config_committed():
    files = subprocess.run(["git", "-C", str(REPO), "ls-files"], capture_output=True,
                           text=True).stdout.split()
    # a full Kconfig dump (a saved .config), not any file named *.config:
    # fw_env.config is the U-Boot environment tool's settings
    def kconfig_dump(f):
        lines = (REPO / f).read_text(errors="replace").splitlines()
        cfg = [l for l in lines if l.startswith(("CONFIG_", "BR2_", "# CONFIG_", "# BR2_"))]
        return len(cfg) > 200 or os.path.basename(f) == ".config"
    assert not [f for f in files if f.endswith(".config") and "kunit" not in f and kconfig_dump(f)]
    for f in files:
        if f.endswith("_defconfig"):
            assert len((REPO / f).read_text().splitlines()) < 200, f


PRODUCTION = ["bbb_gateway_defconfig", "bbb_gateway_preempt_defconfig",
              "bbb_gateway_rt_defconfig", "qemu_arm_gateway_defconfig"]
DEBUG = ["bbb_gateway_debug_defconfig", "qemu_arm_gateway_debug_defconfig"]


def merged(name):
    vals = {}
    for frag in defconfig_fragments(name):
        vals.update(kconfig(frag))
    return vals


def test_production_uboot_is_locked():
    for name in PRODUCTION:
        v = merged(name)
        assert v.get("CONFIG_FIT_SIGNATURE") == "y", name
        assert v.get("CONFIG_LEGACY_IMAGE_FORMAT") == "n", name
        assert v.get("CONFIG_CMD_BOOTZ") == "n", name
        assert v.get("CONFIG_ENV_WRITEABLE_LIST") == "y", name
        assert v.get("CONFIG_ENV_ACCESS_IGNORE_FORCE") == "y", name
        assert v.get("CONFIG_BOOTDELAY") == "-2", name
        assert v.get("CONFIG_ENV_REDUNDANT") == "y", name
        assert all("uboot-debug" not in str(f) for f in defconfig_fragments(name)), name


def test_debug_uboot_is_open():
    for name in DEBUG:
        assert any("uboot-debug" in str(f) for f in defconfig_fragments(name)), name


def test_writeable_list_is_minimal():
    v = kconfig(EXT / "board/common/uboot.fragment")
    flags = v["CONFIG_ENV_FLAGS_LIST_STATIC"].strip('"').split(",")
    names = [f.split(":")[0] for f in flags]
    assert sorted(names) == ["bootcount", "slot", "upgrade_available"]
    assert all(f.endswith("w") for f in flags)
    # bootlimit (an attacker could raise it) and verify (verify=n defeats the
    # FIT signature check in bootm) must never be importable from storage
    # (ADR-0006). They are not in the writeable list, so a stored copy is
    # ignored.
    assert "bootlimit" not in names
    assert "verify" not in names


def test_key_requires_configurations():
    dtsi = (EXT / "board/common/fit/gw-fit-pubkey.dtsi").read_text()
    assert 'required = "conf";' in dtsi
    assert 'algo = "sha256,rsa3072";' in dtsi


def test_fw_env_matches_uboot():
    v = kconfig(EXT / "board/common/uboot.fragment")
    rows = [l.split() for l in (EXT / "board/common/fw_env.config").read_text().splitlines()
            if l.strip() and not l.startswith("#")]
    assert [int(r[1], 16) for r in rows] == [int(v["CONFIG_ENV_OFFSET"], 16),
                                            int(v["CONFIG_ENV_OFFSET_REDUND"], 16)]
    assert all(int(r[2], 16) == int(v["CONFIG_ENV_SIZE"], 16) for r in rows)


def test_genimage_env_offset_matches():
    v = kconfig(EXT / "board/common/uboot.fragment")
    for cfg in (EXT / "board").glob("*/genimage-*.cfg"):
        text = cfg.read_text()
        m = re.search(r"partition u-boot-env \{[^}]*offset = (0x[0-9a-fA-F]+)", text)
        assert m and int(m.group(1), 16) == int(v["CONFIG_ENV_OFFSET"], 16), cfg


def test_boot_script_builds_bootargs_from_fixed_strings():
    env = (EXT / "board/common/uboot-env-common.txt").read_text()
    m = re.search(r"^gw_try=(.*)$", env, re.M)
    assert m
    assert 'setenv bootargs "root=PARTUUID=${gw_disk_id}-0${rootpart} ro rootwait' in m.group(1)
    assert "bootm ${gw_fit_addr}#conf-gateway" in m.group(1)
    assert re.search(r"^bootlimit=3$", env, re.M)


def _br2(name):
    vals = {}
    for line in (EXT / "configs" / name).read_text().splitlines():
        m = re.match(r'^(BR2_\w+)=(.*)$', line)
        if m:
            vals[m.group(1)] = m.group(2).strip('"')
    return vals


def test_production_root_login_is_locked():
    # Non-debug BeagleBone images must not allow passwordless root login
    # (docs/threat-model.md). "*" locks the account: no password matches.
    for name in ["bbb_gateway_defconfig", "bbb_gateway_preempt_defconfig",
                 "bbb_gateway_rt_defconfig"]:
        assert _br2(name).get("BR2_TARGET_GENERIC_ROOT_PASSWD") == "*", name
    # QEMU test images and the debug board image keep an empty password so
    # the pexpect harness and the bring-up console can log in.
    for name in ["qemu_arm_gateway_defconfig", "qemu_arm_gateway_debug_defconfig",
                 "bbb_gateway_debug_defconfig"]:
        assert _br2(name).get("BR2_TARGET_GENERIC_ROOT_PASSWD") == "", name


def _kernel_fragments(name):
    text = (EXT / "configs" / name).read_text()
    m = re.search(r'^BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES="(.*)"$', text, re.M)
    return [pathlib.Path(p.replace("$(BR2_EXTERNAL_GATEWAY_PATH)", str(EXT))) for p in m.group(1).split()]


# symbols a latency-study kernel may change on top of the stock kernel:
# the preemption model and what PREEMPT_RT needs (omap2plus already has EXPERT)
PREEMPTION_ONLY = {"CONFIG_EXPERT", "CONFIG_PREEMPT", "CONFIG_PREEMPT_RT",
                   "CONFIG_PREEMPT_VOLUNTARY", "CONFIG_PREEMPT_NONE", "CONFIG_NO_HZ_FULL"}


def test_latency_kernels_differ_only_in_preemption():
    """RT-LAT-01: stock, PREEMPT and PREEMPT_RT differ only in the preemption
    model (T-HIL-33 runs all three)."""
    stock = "bbb_gateway_defconfig"
    base = _br2(stock)
    base_frags = _kernel_fragments(stock)
    models = {}
    for name in ("bbb_gateway_preempt_defconfig", "bbb_gateway_rt_defconfig"):
        frags = _kernel_fragments(name)
        assert frags[:-1] == base_frags, name
        extra = kconfig(frags[-1])
        assert set(extra) <= PREEMPTION_ONLY, (name, set(extra) - PREEMPTION_ONLY)
        assert extra.get("CONFIG_NO_HZ_FULL", "n") == "n", name
        models[name] = extra
        # the rest of the Buildroot configuration is the stock image's
        other = {k: v for k, v in _br2(name).items() if k != "BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES"}
        assert other == {k: v for k, v in base.items()
                         if k != "BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES"}, name
    assert models["bbb_gateway_preempt_defconfig"].get("CONFIG_PREEMPT") == "y"
    assert models["bbb_gateway_preempt_defconfig"].get("CONFIG_PREEMPT_RT", "n") == "n"
    assert models["bbb_gateway_rt_defconfig"].get("CONFIG_PREEMPT_RT") == "y"


def test_test_tools_only_in_test_images():
    """gw-test-tools (node_sim, the in-guest and on-board test scripts such
    as T-HIL-27's gw_status_stress.py) is in the QEMU and debug images and
    never in a production board image."""
    for name in ["qemu_arm_gateway_defconfig", "qemu_arm_gateway_debug_defconfig",
                 "bbb_gateway_debug_defconfig"]:
        assert _br2(name).get("BR2_PACKAGE_GW_TEST_TOOLS") == "y", name
        assert _br2(name).get("BR2_PACKAGE_PYTHON3") == "y", name
    for name in ["bbb_gateway_defconfig", "bbb_gateway_preempt_defconfig",
                 "bbb_gateway_rt_defconfig"]:
        assert "BR2_PACKAGE_GW_TEST_TOOLS" not in _br2(name), name
