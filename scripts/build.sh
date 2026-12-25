#!/usr/bin/env bash
# Build rtl8197d images and kmod-rtl8196e-dsa.
# PROFILE=images (default) uses the published Smart Box image configuration.
# PROFILE=all uses the configuration that builds the full package set.
# PROFILE=smartbox-one or smartbox-n300 uses the image configuration; both
# devices are built together because CONFIG_TARGET_MULTI_PROFILE is enabled.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OPENWRT_DIR="${OPENWRT_DIR:-$ROOT/openwrt}"
JOBS="${JOBS:-$(nproc)}"
PROFILE="${PROFILE:-images}"

if [[ ! -d "$OPENWRT_DIR" ]]; then
  echo "OpenWrt tree not found: $OPENWRT_DIR" >&2
  exit 1
fi

case "$PROFILE" in
  images|smartbox-one|smartbox-n300|beeline_smartbox-one|beeline_smartbox-n300)
    CONFIG="$ROOT/configs/smartbox-images.config"
    ;;
  all|all-packages)
    CONFIG="$ROOT/configs/all-packages.diffconfig"
    ;;
  *)
    echo "Unknown PROFILE: $PROFILE" >&2
    exit 1
    ;;
esac

cp -a "$CONFIG" "$OPENWRT_DIR/.config"
make -C "$OPENWRT_DIR" defconfig
make -C "$OPENWRT_DIR" -j"$JOBS"
make -C "$OPENWRT_DIR" package/kernel/rtl8196e-dsa/compile -j"$JOBS"

echo "Build finished. Images:"
find "$OPENWRT_DIR/bin/targets/rtl8197d" -type f \( -name '*sysupgrade.bin' -o -name '*factory*' -o -name '*sercomm*' \) -printf '%p\n' | sort || true

"$ROOT/scripts/check-lexra.sh" "$OPENWRT_DIR"
