#!/usr/bin/env bash
# Build single packages for the Smart Box One without the whole firmware.
# Usage: build-package.sh PACKAGE...     names as in "apk add"
#   OPENWRT_DIR  OpenWrt tree, made on the first run (default: openwrt in the repository)
#   OUT          where the finished .apk files go (default: out in the repository)
# The first run also builds the cross toolchain and the kernel, the next ones only the packages.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OPENWRT_DIR="${OPENWRT_DIR:-$ROOT/openwrt}"
OUT="${OUT:-$ROOT/out}"
JOBS="${JOBS:-$(nproc)}"
[ $# -gt 0 ] || { sed -n '2,6s/^# //p' "$0"; exit 1; }

run() { # make, and once more with one job and the full log when it fails
	make -C "$OPENWRT_DIR" "$@" -j"$JOBS" || make -C "$OPENWRT_DIR" "$@" -j1 V=s
}

if [ ! -f "$OPENWRT_DIR/.tree-ready" ]; then
	# An empty repository makes setup-openwrt.sh fetch one commit, not the whole history
	if [ ! -d "$OPENWRT_DIR/.git" ]; then
		git init -q "$OPENWRT_DIR"
		git -C "$OPENWRT_DIR" remote add origin https://github.com/openwrt/openwrt.git
	fi
	bash "$ROOT/scripts/setup-openwrt.sh" "$OPENWRT_DIR"
	touch "$OPENWRT_DIR/.tree-ready"
fi

# Packages and feed recipes of this repository may have changed since the tree was made
cp -a "$ROOT/package/." "$OPENWRT_DIR/package/"
cp -a "$ROOT/feeds-overlay/packages/." "$OPENWRT_DIR/feeds/packages/"

# The configuration of the firmware, see "Configure" in .github/workflows/build.yml
grep -vE '^CONFIG_PACKAGE_[^=]+=m$|smartbox-n300|kmod-rtl8192[cd]|rtl8192[cd]e-firmware' \
	"$ROOT/configs/smartbox-images.config" > "$OPENWRT_DIR/.config"
cat "$ROOT/configs/github-build.packages" >> "$OPENWRT_DIR/.config"
for name in "$@"; do
	grep -qxE "CONFIG_PACKAGE_$name=[ym]" "$OPENWRT_DIR/.config" || echo "CONFIG_PACKAGE_$name=m" >> "$OPENWRT_DIR/.config"
done
make -C "$OPENWRT_DIR" defconfig

targets=()
for name in "$@"; do
	grep -qxE "CONFIG_PACKAGE_$name=[ym]" "$OPENWRT_DIR/.config" ||
		{ echo "unknown package, or its dependencies cannot be met: $name" >&2; exit 1; }
	# Several packages can come from one recipe: find its directory
	source=$(awk -v p="$name" '/^Source-Makefile: /{m=$2} $1=="Package:" && $2==p {print m; exit}' "$OPENWRT_DIR/tmp/.packageinfo")
	[ -n "$source" ] || { echo "no recipe of $name" >&2; exit 1; }
	targets+=("$(dirname "$source")/compile")
done

if ! compgen -G "$OPENWRT_DIR/staging_dir/toolchain-*/stamp/.package-toolchain-ready" > /dev/null; then
	run tools/install
	run toolchain/install
	for dir in "$OPENWRT_DIR"/staging_dir/toolchain-*/; do touch "${dir}stamp/.package-toolchain-ready"; done
fi
# Every package depends on the kernel tree, also the ones without modules
run target/linux/compile
mapfile -t targets < <(printf '%s\n' "${targets[@]}" | sort -u)
for target in "${targets[@]}"; do run "$target"; done

mkdir -p "$OUT"
apk="$OPENWRT_DIR/staging_dir/host/bin/apk"
objdump=$(echo "$OPENWRT_DIR"/staging_dir/toolchain-*/bin/mips-openwrt-linux-musl-objdump)
status=0
for name in "$@"; do
	file=$(find "$OPENWRT_DIR/bin" -name "$name-[0-9]*.apk" -printf '%T@ %p\n' | sort -n | tail -n 1 | cut -d' ' -f2-)
	[ -n "$file" ] || { echo "no .apk of $name" >&2; status=1; continue; }
	cp "$file" "$OUT/"
	dir=$(mktemp -d)
	"$apk" extract --allow-untrusted --destination "$dir" "$file" > /dev/null
	bad=0
	while IFS= read -r elf; do
		"$objdump" -f "$elf" > /dev/null 2>&1 || continue
		count=$("$objdump" -d "$elf" | awk '$3 ~ /^(lwl|lwr|swl|swr)$/ {c++} END {print c+0}')
		[ "$count" -eq 0 ] || echo "FORBIDDEN $count lwl/lwr/swl/swr in ${elf#"$dir"}"
		bad=$((bad + count))
	done < <(find "$dir" -type f)
	[ "$bad" -eq 0 ] || status=1
	echo "$(basename "$file"): $(stat -c %s "$file") bytes, $(du -sb "$dir" | cut -f1) unpacked, forbidden instructions: $bad"
	rm -rf "$dir"
done
exit "$status"
