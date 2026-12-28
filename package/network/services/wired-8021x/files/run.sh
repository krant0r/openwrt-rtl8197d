#!/bin/sh
# Usage: run.sh hostapd|wpa_supplicant [arguments]
#
# Every hostapd and wpa_supplicant of OpenWrt tries to take the ubus name "hostapd" or
# "wpa_supplicant", which belongs to the one that serves Wi-Fi. Only one can have it, so
# let that one be first. The second works without it.
ubus -t 60 wait_for "$1" ||
	logger -t wired-8021x -p daemon.warn "the $1 of Wi-Fi is not running, starting without it"
prog="$1"
shift
exec "/usr/sbin/$prog" "$@"
