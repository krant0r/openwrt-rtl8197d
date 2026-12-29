#!/usr/bin/env bash
# Sort the Smart Box One images by bootloader and give them clear names.
# Usage: collect-images.sh <bin/targets/rtl8197d/generic> <output> <revision>
set -euo pipefail

src=$1 out=$2 rev=$3

pick() { # <suffix>: the only image with this ending
	local files=("$src"/*smartbox-one-squashfs-"$1")
	if [ "${#files[@]}" -ne 1 ] || [ ! -f "${files[0]}" ]; then
		echo "no single image *$1" >&2
		return 1
	fi
	echo "${files[0]}"
}

mkdir -p "$out/dlink" "$out/sercomm" "$out/mouseboot" "$out/mouseboot-v5"
dlink=$(pick factory-dir815ac.bin)
sercomm=$(pick sysupgrade.bin)
beeline=$(pick factory-beeline.img)
mouseboot=$(pick sysupgrade-mouseboot.bin)
mouseboot5=$(pick sysupgrade-mouseboot-v5.bin)

# sysupgrade and the D-Link web UI take the same file
cp "$dlink" "$out/dlink/smartbox-one_${rev}_dlink_sysupgrade.bin"
# The D-Link recovery page takes it without the 20-byte web UI trailer
head -c -20 "$dlink" > "$out/dlink/smartbox-one_${rev}_dlink_emergency.bin"
cp "$sercomm" "$out/sercomm/smartbox-one_${rev}_sercomm_sysupgrade.bin"
cp "$beeline" "$out/sercomm/smartbox-one_${rev}_sercomm_beeline-web.img"
# For the update page of MouseBOOT, partition 3, and for sysupgrade. v4 and v5 have different layouts
cp "$mouseboot" "$out/mouseboot/smartbox-one_${rev}_mouseboot-v4_sysupgrade.bin"
cp "$mouseboot5" "$out/mouseboot-v5/smartbox-one_${rev}_mouseboot-v5_sysupgrade.bin"

for dir in dlink sercomm mouseboot mouseboot-v5; do
	cp "$src"/*.manifest "$out/$dir/"
	(cd "$out/$dir" && sha256sum smartbox-one_* > SHA256SUMS)
done
