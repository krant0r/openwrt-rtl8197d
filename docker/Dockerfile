# Build environment for single packages, the same system as in .github/workflows/build.yml.
# How to use it: docs/building-packages.en.md
FROM ubuntu:24.04

RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential clang flex bison gawk gettext git libncurses-dev libssl-dev python3 \
      python3-setuptools rsync swig unzip wget zlib1g-dev file time zstd curl ca-certificates \
      qemu-user-static \
    && rm -rf /var/lib/apt/lists/*

# OpenWrt refuses to build some of its tools as root
RUN useradd -m -u 1000 build 2>/dev/null || useradd -m build \
    && mkdir -p /work /out && chown build:build /work /out
USER build
WORKDIR /work

# GitHub mirrors: the same commits, without the rate limits of git.openwrt.org
RUN git config --global url."https://github.com/openwrt/packages.git".insteadOf https://git.openwrt.org/feed/packages.git \
    && git config --global url."https://github.com/openwrt/luci.git".insteadOf https://git.openwrt.org/project/luci.git \
    && git config --global url."https://github.com/openwrt/routing.git".insteadOf https://git.openwrt.org/feed/routing.git \
    && git config --global url."https://github.com/openwrt/telephony.git".insteadOf https://git.openwrt.org/feed/telephony.git

CMD ["bash"]
