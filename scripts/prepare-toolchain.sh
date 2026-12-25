#!/usr/bin/env bash
# Build the Lexra RLX5281 toolchain (binutils 2.45.1, GCC 15.2.0, musl).
# Go and Rust Lexra patches are copied into the packages feed by setup-openwrt.sh
# and are compiled when those packages are built.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OPENWRT_DIR="${OPENWRT_DIR:-$ROOT/openwrt}"
JOBS="${JOBS:-$(nproc)}"
CONFIG="${CONFIG:-$ROOT/configs/smartbox-images.config}"

if [[ ! -d "$OPENWRT_DIR" ]]; then
  echo "OpenWrt tree not found: $OPENWRT_DIR" >&2
  echo "Run scripts/setup-openwrt.sh first." >&2
  exit 1
fi

need=(
  "$OPENWRT_DIR/toolchain/gcc/patches-15.x/990-Lexra.patch"
  "$OPENWRT_DIR/toolchain/gcc/patches-15.x/991-lexra-no-lwl-lwr.patch"
  "$OPENWRT_DIR/toolchain/binutils/patches/2.45.1/990-Lexra.patch"
  "$OPENWRT_DIR/toolchain/musl/patches/990-Lexra.patch"
)
for f in "${need[@]}"; do
  if [[ ! -f "$f" ]]; then
    echo "Missing Lexra toolchain patch: $f" >&2
    exit 1
  fi
done

cp -a "$CONFIG" "$OPENWRT_DIR/.config"
make -C "$OPENWRT_DIR" defconfig
make -C "$OPENWRT_DIR" toolchain/install -j"$JOBS"

echo "Toolchain installed under $OPENWRT_DIR/staging_dir"
