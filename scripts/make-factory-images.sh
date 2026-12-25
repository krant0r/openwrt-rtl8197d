#!/usr/bin/env bash
# Factory and sysupgrade images are produced by target/linux/rtl8197d/image/Makefile:
#   mkcs6c.py       Realtek cs6c image (N300 sysupgrade/factory, Smart Box One factory-cs6c)
#   mksercomm.py    Sercomm mtd4 sysupgrade image (Smart Box One)
#   mkbeeline.py    stock Beeline web-UI factory image (Smart Box One)
#   mkdir815ac.py   D-Link DIR-815/AC web-UI factory image (Smart Box One)
# Rebuilds the image step of an already compiled tree.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OPENWRT_DIR="${OPENWRT_DIR:-$ROOT/openwrt}"
JOBS="${JOBS:-$(nproc)}"

if [[ ! -d "$OPENWRT_DIR" ]]; then
  echo "OpenWrt tree not found: $OPENWRT_DIR" >&2
  exit 1
fi

make -C "$OPENWRT_DIR" target/linux/install -j"$JOBS"

echo "Images:"
find "$OPENWRT_DIR/bin/targets/rtl8197d" -type f \( -name '*.bin' -o -name '*.img' \) -printf '%p\n' | sort
