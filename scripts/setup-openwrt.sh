#!/usr/bin/env bash
# Prepare an OpenWrt tree for the RTL8197D / Lexra RLX5281 port.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OPENWRT_DIR="${OPENWRT_DIR:-$ROOT/openwrt}"
OPENWRT_URL="${OPENWRT_URL:-https://github.com/openwrt/openwrt.git}"
OPENWRT_COMMIT="$(tr -d '[:space:]' < "$ROOT/configs/openwrt-commit.txt")"

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
  echo "Usage: $(basename "$0") [openwrt-dir]"
  exit 0
fi
if [[ $# -ge 1 ]]; then
  OPENWRT_DIR="$1"
fi

if [[ ! -d "$OPENWRT_DIR/.git" ]]; then
  echo "Cloning OpenWrt into $OPENWRT_DIR"
  git clone "$OPENWRT_URL" "$OPENWRT_DIR"
fi

git -C "$OPENWRT_DIR" fetch --depth 1 origin "$OPENWRT_COMMIT" || git -C "$OPENWRT_DIR" fetch origin "$OPENWRT_COMMIT"
git -C "$OPENWRT_DIR" checkout --detach "$OPENWRT_COMMIT"

echo "Applying OpenWrt patches"
for part in "$ROOT"/patches/openwrt/*.patch; do
  git -C "$OPENWRT_DIR" apply --whitespace=nowarn "$part"
done

copy_overlay() {
  local src="$1"
  local dest="$2"
  mkdir -p "$dest"
  cp -a "$src"/. "$dest"/
}

echo "Overlaying target, packages and toolchain patches"
copy_overlay "$ROOT/target" "$OPENWRT_DIR/target"

fw_b64="$OPENWRT_DIR/target/linux/rtl8197d/base-files/lib/firmware/rtlwifi/rtl8192eefw.bin.b64"
fw_bin="$OPENWRT_DIR/target/linux/rtl8197d/base-files/lib/firmware/rtlwifi/rtl8192eefw.bin"
if [[ -f "$fw_b64" && ! -f "$fw_bin" ]]; then
  base64 -d "$fw_b64" > "$fw_bin"
fi

copy_overlay "$ROOT/package" "$OPENWRT_DIR/package"
copy_overlay "$ROOT/toolchain" "$OPENWRT_DIR/toolchain"

if [[ -f "$ROOT/public-key.pem" ]]; then
  cp -a "$ROOT/public-key.pem" "$OPENWRT_DIR/public-key.pem"
fi

cp -a "$ROOT/configs/feeds.conf" "$OPENWRT_DIR/feeds.conf"

echo "Updating feeds"
"$OPENWRT_DIR/scripts/feeds" update -a

pin_feed() {
  local name="$1"
  local commit="$2"
  local dir="$OPENWRT_DIR/feeds/$name"
  if [[ -d "$dir/.git" ]]; then
    git -C "$dir" fetch --depth 1 origin "$commit" || git -C "$dir" fetch origin "$commit" || true
    git -C "$dir" checkout --detach "$commit"
  else
    echo "warning: feed $name is not a git checkout" >&2
  fi
}

while IFS= read -r line || [[ -n "$line" ]]; do
  [[ -z "$line" || "$line" == \#* ]] && continue
  name="$(awk '{print $2}' <<<"$line")"
  commit="${line##*^}"
  pin_feed "$name" "$commit"
done < "$ROOT/configs/feeds.buildinfo"

apply_feed_patch() {
  local name="$1"
  local patch="$2"
  local dir="$OPENWRT_DIR/feeds/$name"
  if [[ -f "$patch" && -d "$dir" ]]; then
    echo "Patching feed $name"
    git -C "$dir" apply --whitespace=nowarn "$patch"
  fi
}

apply_feed_patch packages "$ROOT/patches/feeds/packages/0001-lexra-and-gcc15.patch"
apply_feed_patch routing "$ROOT/patches/feeds/routing/0001-lexra-gcc15.patch"
apply_feed_patch telephony "$ROOT/patches/feeds/telephony/0001-lexra-gcc15.patch"
apply_feed_patch luci "$ROOT/patches/feeds/luci/0001-no-transmit-power-setting.patch"

if [[ -d "$ROOT/feeds-overlay/packages" ]]; then
  echo "Overlaying Lexra patches onto the packages feed"
  copy_overlay "$ROOT/feeds-overlay/packages" "$OPENWRT_DIR/feeds/packages"
fi

# GitHub contents upload does not preserve the executable bit.
chmod +x "$ROOT"/scripts/*.sh || true
find "$OPENWRT_DIR/target/linux/rtl8197d" "$OPENWRT_DIR/package/podkop-lexra" -type f \( -name '*.sh' -o -name '*.py' -o -name '*.init' -o -path '*/etc/init.d/*' -o -path '*/etc/board.d/*' -o -path '*/etc/uci-defaults/*' -o -path '*/etc/hotplug.d/*' -o -name failsafe -o -name lists-recovered -o -name podkop \) -exec chmod +x {} +

echo "Installing feeds"
"$OPENWRT_DIR/scripts/feeds" install -a

echo "OpenWrt tree is ready: $OPENWRT_DIR"
echo "Next: scripts/prepare-toolchain.sh && scripts/build.sh"
