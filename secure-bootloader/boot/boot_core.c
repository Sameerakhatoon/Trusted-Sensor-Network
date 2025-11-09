/* SPDX-License-Identifier: Apache-2.0 */
#include "boot_core.h"

#include <string.h>

#include "tsn_layout.h"

static void read_otp(boot_platform_t *p)
{
    bool t = false;
    bool any = false;
    if (p->otp == NULL) {
        return;
    }
    otp_ctr_init(p->otp);
    p->in.otp_app = otp_ctr_read(OTP_CTR_APP, &t);
    any = any || t;
    p->in.otp_golden = otp_ctr_read(OTP_CTR_GOLDEN, &t);
    any = any || t;
    p->in.otp_keyserial = otp_ctr_read(OTP_CTR_KEYSERIAL, &t);
    any = any || t;
    p->in.otp_rootrev = otp_ctr_read(OTP_CTR_ROOTREV, &t);
    any = any || t;
    /* SB-CTR-06: OTP ahead of the flash floor means the metadata was
     * rolled back (for example S2/S3 erased by a compromised app). */
    if (p->in.st.valid && ((p->in.otp_app > p->in.st.sec_floor) ||
                           (p->in.otp_golden > p->in.st.golden_sec_floor) ||
                           (p->in.otp_keyserial > p->in.st.key_serial_floor))) {
        any = true;
    }
    p->in.otp_tamper = any;
}

static int catch_up_otp(const boot_platform_t *p, const bs_state_t *st)
{
    int rc = OTP_CTR_OK;
    if (p->otp == NULL) {
        return OTP_CTR_OK;
    }
    /* Idempotent: programs only bytes that are not yet 0x00. */
    if (otp_ctr_raise_to(OTP_CTR_APP, st->sec_floor) == OTP_CTR_ERR) {
        rc = OTP_CTR_ERR;
    }
    if (otp_ctr_raise_to(OTP_CTR_GOLDEN, st->golden_sec_floor) == OTP_CTR_ERR) {
        rc = OTP_CTR_ERR;
    }
    if (otp_ctr_raise_to(OTP_CTR_KEYSERIAL, st->key_serial_floor) == OTP_CTR_ERR) {
        rc = OTP_CTR_ERR;
    }
    if (otp_ctr_raise_to(OTP_CTR_ROOTREV, st->root_revoked_mask) == OTP_CTR_ERR) {
        rc = OTP_CTR_ERR;
    }
    return rc;
}

void boot_run(boot_platform_t *p, boot_decision_t *d, boot_result_t *res)
{
    bs_state_t now;

    (void)memset(res, 0, sizeof(*res));
    res->bs_init_rc = bs_init(p->flash);
    (void)bs_read(&p->in.st);
    read_otp(p);
    boot_decide(&p->in, &p->env, d);

    if (d->write) {
        res->write_rc = bs_boot_transition(&d->next, d->event, d->reason);
        if ((res->write_rc != BS_OK) && (d->mode == BOOT_MODE_TRIAL)) {
            /* The attempt could not be counted: never start an uncounted
             * trial. Fall back to the last committed image without a write. */
            boot_inputs_t in2 = p->in;
            in2.st.trial_slot = TSN_SLOT_NONE;
            for (uint8_t s = 0u; s <= TSN_SLOT_B; s++) {
                if ((in2.st.state[s] == BS_ST_PENDING) || (in2.st.state[s] == BS_ST_TRIAL)) {
                    in2.st.state[s] = BS_ST_EMPTY;
                }
            }
            boot_decide(&in2, &p->env, d);
            d->write = false;
        }
    }
    (void)bs_read(&now);
    res->meta_seq = now.seq;
    if (p->otp != NULL) {
        res->otp_rc = catch_up_otp(p, &now);
    }
}
