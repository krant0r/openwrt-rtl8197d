PART_NAME=firmware
REQUIRE_IMAGE_METADATA=0

platform_check_image() {
	local board=$(board_name)
	local magic="$(get_magic_long "$1")"

	case "$board" in
	beeline,smartbox-one)
		# D-Link DIR-815/AC bootloader layout (has a "MAC" partition):
		# only the cr6b image (factory-dir815ac.bin) boots there.
		if [ -n "$(find_mtd_index MAC)" ]; then
			[ "$magic" != "63723662" ] && {
				echo "Invalid image magic '$magic' for $board with D-Link bootloader (expected cr6b = 63723662)."
				return 1
			}
			return 0
		fi

		# Sercomm Boot F.0.0.3 requires Ser\0 dual-image header (0x53657200)
		[ "$magic" != "53657200" ] && {
			echo "Invalid image magic '$magic' for $board (expected Ser\\0 = 53657200)."
			return 1
		}
		;;
	beeline,smartbox-n300)
		# Realtek bootloader requires cs6c (0x63733663) or xs6c (0x78733663)
		[ "$magic" != "63733663" -a "$magic" != "78733663" ] && {
			echo "Invalid image magic '$magic' for $board (expected cs6c/xs6c)."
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
