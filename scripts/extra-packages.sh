#!/usr/bin/env bash
# Collect the built packages that are not in the image, with an index, so that
#   apk add --allow-untrusted --repository <dir>/packages.adb <name>
# installs one with everything it needs. Kernel modules only fit the image of
# the same build.
set -euo pipefail

openwrt=${1:?usage: extra-packages.sh OPENWRT_DIR OUTPUT_DIR}
out=${2:?usage: extra-packages.sh OPENWRT_DIR OUTPUT_DIR}
apk=$openwrt/staging_dir/host/bin/apk

shopt -s nullglob
databases=("$openwrt"/build_dir/target-*/root*/lib/apk/db/installed)
[ ${#databases[@]} -gt 0 ] || { echo "no package database of the image found" >&2; exit 1; }
installed=$(sed -n 's/^P://p' "${databases[@]}" | sort -u)

mkdir -p "$out"
while IFS= read -r file; do
	name=$(basename "$file" .apk | sed -E 's/-[0-9][^-]*(-r[0-9]+)?$//')
	grep -qxF -- "$name" <<<"$installed" || cp "$file" "$out/"
done < <(find "$openwrt/bin/targets" "$openwrt/bin/packages" -name '*.apk')

files=("$out"/*.apk)
[ ${#files[@]} -gt 0 ] || { echo "no extra packages"; exit 0; }
sign=()
[ ! -s "$openwrt/private-key.pem" ] || sign=(--sign "$openwrt/private-key.pem")
"$apk" mkndx --allow-untrusted "${sign[@]}" --output "$out/packages.adb" "${files[@]}"
ls -l "$out"
