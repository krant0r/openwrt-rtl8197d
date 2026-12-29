PART_NAME=firmware
REQUIRE_IMAGE_METADATA=0

# Unsigned integer of 4 bytes at an offset of a file: be32 <file> <offset>
be32() {
	echo $((0x0$(dd if="$1" bs=1 skip="$2" count=4 2>/dev/null | hexdump -v -e '1/1 "%02x"')))
}
le32() {
	echo $((0x0$(dd if="$1" bs=1 skip="$2" count=4 2>/dev/null | hexdump -v -e '1/1 "%02x"' | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/')))
}

bad_image() {
	echo "Image refused: $*. Download it again and compare its sha256."
	return 1
}

# The image must fit into the partition it is written to
check_image_size() { # <size>
	local part="$(sed -n "s/^mtd[0-9]*: \([0-9a-f]*\) .* \"$PART_NAME\"$/\1/p" /proc/mtd)"
	[ -n "$part" ] || { bad_image "no $PART_NAME partition"; return 1; }
	[ "$1" -le $((0x$part)) ] || bad_image "$1 bytes do not fit into $((0x$part))"
}

# FWSUM1 record of mkdir815ac.py, see /etc/init.d/fwcheck
check_fwsum() { # <file> <size>
	local block=1 tag ksum rblocks rsum
	while [ $((block * 65536)) -lt "$2" ]; do
		[ "$(dd if="$1" bs=65536 skip=$block count=1 2>/dev/null | head -c 4)" = hsqs ] && break
		block=$((block + 1))
	done
	read -r tag ksum rblocks rsum <<-EOF
		$(dd if="$1" bs=256 skip=$((block * 256 - 1)) count=1 2>/dev/null | tr -d '\000')
	EOF
	[ "$tag" = FWSUM1 ] || { bad_image "no checksum in it"; return 1; }
	[ "$(dd if="$1" bs=256 count=$((block * 256 - 1)) 2>/dev/null | md5sum | cut -d' ' -f1)" = "$ksum" ] &&
	[ "$(dd if="$1" bs=4096 skip=$((block * 16)) count="$rblocks" 2>/dev/null | md5sum | cut -d' ' -f1)" = "$rsum" ] ||
		bad_image "wrong checksum, the file is damaged"
}

# cr6b header (magic, entry, flash address, length), body, and the 20-byte
# trailer of the D-Link web UI: MD5 of a fixed key and the file before it. The
# image for the recovery page comes without the trailer.
check_dlink_image() { # <file>
	local size=$(wc -c < "$1") len=$(be32 "$1" 12) sum

	[ "$(be32 "$1" 8)" -eq $((0x30000)) ] || { bad_image "its flash address is not 0x30000"; return 1; }
	check_image_size "$size" || return 1

	if [ "$size" -eq $((16 + len)) ]; then
		check_fwsum "$1" "$size"
		return
	fi
	[ "$size" -eq $((16 + len + 20)) ] || { bad_image "$size bytes instead of $((16 + len + 20))"; return 1; }
	sum="$({
		printf '\256\156\027\233\132\326\103\057\256\340\327\046\063\046\004\365'
		head -c $((16 + len)) "$1"
	} | md5sum | cut -d' ' -f1)00c0ffee"
	[ "$(tail -c 20 "$1" | hexdump -v -e '1/1 "%02x"')" = "$sum" ] ||
		bad_image "wrong checksum, the file is damaged"
}

# Header of mksercomm.py: flash address, length and CRC32 of the kernel and of
# the rootfs. gzip is the only CRC32 in busybox.
check_sercomm_image() { # <file>
	local size=$(wc -c < "$1") field addr len

	check_image_size "$size" || return 1
	# End marker of the rootfs: sysupgrade puts the saved configuration there
	[ "$(tail -c 4 "$1" | hexdump -v -e '1/1 "%02x"')" = deadc0de ] || { bad_image "the file is cut short"; return 1; }
	for field in 16 40; do
		addr=$(($(le32 "$1" $field) - 0x3d0000))
		len=$(le32 "$1" $((field + 4)))
		[ "$addr" -ge 256 ] && [ "$len" -gt 0 ] && [ $((addr + len)) -le "$size" ] || {
			bad_image "the file is cut short or not for this router"
			return 1
		}
		[ "$(tail -c +$((addr + 1)) "$1" | head -c "$len" | gzip -c | tail -c 8 | head -c 4 | hexdump -v -e '1/1 "%02x"')" = \
		  "$(dd if="$1" bs=1 skip=$((field + 8)) count=4 2>/dev/null | hexdump -v -e '1/1 "%02x"')" ] || {
			bad_image "wrong checksum, the file is damaged"
			return 1
		}
	done
}

# Header of mkmouseboot.py: offset, length and CRC32 of the kernel and of the rootfs
check_mouseboot_image() { # <file>
	local size=$(wc -c < "$1") field off len part

	# v4 and v5 of MouseBOOT want the rootfs at different places. The partition
	# "kernel" ends there.
	part="$(sed -n 's/^mtd[0-9]*: \([0-9a-f]*\) .* "kernel"$/\1/p' /proc/mtd)"
	[ "$(be32 "$1" 20)" -eq $((0x$part)) ] || { bad_image "it is for another version of MouseBOOT"; return 1; }
	check_image_size "$size" || return 1
	# The length of the kernel, on whole 64 KiB, and the end marker of the image: sysupgrade puts the saved configuration there
	[ "$size" -eq $(((($(be32 "$1" 8) + $(be32 "$1" 12) + 65535) & ~65535) + 4)) ] &&
	[ "$(tail -c 4 "$1" | hexdump -v -e '1/1 "%02x"')" = deadc0de ] || { bad_image "the file is cut short"; return 1; }
	for field in "8 12 16" "20 24 28"; do
		set -- "$1" $field
		off=$(be32 "$1" "$2")
		len=$(be32 "$1" "$3")
		[ "$(tail -c +$((off + 1)) "$1" | head -c "$len" | gzip -c | tail -c 8 | head -c 4 | hexdump -v -e '1/1 "%02x"' | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/')" = \
		  "$(dd if="$1" bs=1 skip="$4" count=4 2>/dev/null | hexdump -v -e '1/1 "%02x"')" ] || {
			bad_image "wrong checksum, the file is damaged"
			return 1
		}
	done
}

platform_check_image() {
	local board=$(board_name)
	local magic="$(get_magic_long "$1")"

	case "$board" in
	beeline,smartbox-one)
		# MouseBOOT layout. MBF1 is the image, MBP1 the same with a header for the page of MouseBOOT
		if [ -n "$(find_mtd_index u-state)" ]; then
			[ "$magic" != "4d424631" ] && {
				echo "Invalid image magic '$magic' for $board with MouseBOOT (expected MBF1 = 4d424631, file *_mouseboot-v4_sysupgrade.bin or *_mouseboot-v5_sysupgrade.bin)."
				return 1
			}
			check_mouseboot_image "$1"
			return
		fi

		# D-Link DIR-815/AC bootloader layout (has a "MAC" partition):
		# only the cr6b image (factory-dir815ac.bin) boots there.
		if [ -n "$(find_mtd_index MAC)" ]; then
			[ "$magic" != "63723662" ] && {
				echo "Invalid image magic '$magic' for $board with D-Link bootloader (expected cr6b = 63723662)."
				return 1
			}
			check_dlink_image "$1"
			return
		fi

		# Sercomm Boot F.0.0.3 requires Ser\0 dual-image header (0x53657200)
		[ "$magic" != "53657200" ] && {
			echo "Invalid image magic '$magic' for $board (expected Ser\\0 = 53657200)."
			return 1
		}
		check_sercomm_image "$1" || return 1
		;;
	beeline,smartbox-n300)
		# Realtek bootloader requires cs6c (0x63733663) or xs6c (0x78733663)
		[ "$magic" != "63733663" -a "$magic" != "78733663" ] && {
			echo "Invalid image magic '$magic' for $board (expected cs6c/xs6c)."
			return 1
		}
		check_image_size "$(wc -c < "$1")" || return 1
		[ "$(wc -c < "$1")" -ge $((16 + $(be32 "$1" 12))) ] || {
			bad_image "the file is cut short"
			return 1
		}
		;;
	*)
		echo "Unsupported board: $board"
		return 1
		;;
	esac

	return 0
}

platform_do_upgrade() {
	default_do_upgrade "$1"
}
