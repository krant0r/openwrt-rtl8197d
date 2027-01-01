#!/bin/bash
# Build hwprobe.ko with the kernel tree of this checkout.
set -euo pipefail
cd "$(dirname "$0")"
W=$(cd ../../openwrt && pwd)
K=$(echo "$W"/build_dir/target-*/linux-rtl8197d_generic/linux-6.*)
export STAGING_DIR=$W/staging_dir
PATH=$W/staging_dir/host/bin:$(echo "$W"/staging_dir/toolchain-*/bin):$PATH
make -C "$K" M="$PWD" ARCH=mips CROSS_COMPILE=mips-openwrt-linux-musl- \
	KBUILD_MODPOST_WARN=1 modules
strings hwprobe.ko | grep vermagic
