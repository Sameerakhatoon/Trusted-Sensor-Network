# SPDX-License-Identifier: Apache-2.0
# Pinned build and test image (BM-BLD-01). CI and the bench build inside it.
# Pin the base image by digest when the image is first built and pushed.
FROM ubuntu:24.04

ARG ARM_GNU_VERSION=13.3.rel1
# SHA-256 from the checksum file Arm publishes next to the tarball on
# developer.arm.com (the same URL with .sha256asc appended). The build
# refuses to continue while it is empty, so the pin cannot be skipped.
ARG ARM_GNU_SHA256=95c011cee430e64dd6087c75c800f04b9c49832cc1000127a92a97f9c8d83af4
ARG RENODE_VERSION=1.17.0

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates curl xz-utils git cmake ninja-build python3 python3-venv \
        gcc gcovr cppcheck clang-tidy clang-format binutils make \
    && rm -rf /var/lib/apt/lists/*

# Arm GNU Toolchain, by exact URL and SHA-256.
RUN test -n "${ARM_GNU_SHA256}" && curl -fsSL -o /tmp/arm.tar.xz \
      https://developer.arm.com/-/media/Files/downloads/gnu/13.3.rel1/binrel/arm-gnu-toolchain-13.3.rel1-x86_64-arm-none-eabi.tar.xz \
    && echo "${ARM_GNU_SHA256}  /tmp/arm.tar.xz" | sha256sum -c - \
    && mkdir -p /opt/arm && tar -xf /tmp/arm.tar.xz -C /opt/arm --strip-components=1 && rm /tmp/arm.tar.xz
ENV PATH=/opt/arm/bin:$PATH

# Renode portable release.
RUN curl -fsSL -o /tmp/renode.tar.gz \
      https://github.com/renode/renode/releases/download/v${RENODE_VERSION}/renode-${RENODE_VERSION}.linux-portable-dotnet.tar.gz \
    && mkdir -p /opt/renode && tar -xzf /tmp/renode.tar.gz -C /opt/renode --strip-components=1 && rm /tmp/renode.tar.gz
ENV PATH=/opt/renode:$PATH

COPY tools/requirements.txt /tmp/requirements.txt
RUN python3 -m venv /opt/venv && /opt/venv/bin/pip install --no-cache-dir -r /tmp/requirements.txt \
    && /opt/venv/bin/pip install --no-cache-dir -r /opt/renode/tests/requirements.txt
ENV PATH=/opt/venv/bin:$PATH
