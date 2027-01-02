# Packages

[Русский](packages.md)

For the Smart Box One. These are the main packages, libraries and other dependencies are installed by themselves. The full list of what is in the firmware, with versions: the file `packages.manifest` in the [release](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).

- [Already in the firmware](#already-in-the-firmware)
- [Can be added](#can-be-added)

## Already in the firmware

Nothing has to be installed.

### Web interface

| # | Package | What for |
|---|---|---|
| 1 | `luci`, `luci-theme-bootstrap`, `luci-i18n-base-ru` | LuCI, Russian language |
| 2 | `luci-app-firewall`, `luci-i18n-firewall-ru` | firewall page |
| 3 | `luci-app-package-manager`, `luci-i18n-package-manager-ru` | package installation in LuCI |

### Network

| # | Package | What for |
|---|---|---|
| 1 | `kmod-rtl8196e-dsa` | switch ports and hardware NAT |
| 2 | `firewall4`, `kmod-nft-offload`, `kmod-nft-tproxy` | firewall, NAT offload, base for Podkop |
| 3 | `ppp`, `ppp-mod-pppoe`, `luci-proto-ppp` | PPPoE |
| 4 | `dnsmasq` | DNS and DHCP |
| 5 | `odhcp6c`, `odhcpd-ipv6only`, `luci-proto-ipv6` | IPv6 |
| 6 | `kmod-tcp-bbr` | TCP BBR |
| 7 | `socat` | a TCP/UDP/UNIX relay: port forwarding for the cases that the firewall cannot cover |

### Wi-Fi

| # | Package | What for |
|---|---|---|
| 1 | `wpad-mesh-mbedtls` | access point, client, WPA2 and WPA3, mesh, 802.1X |
| 2 | `kmod-rtl8192ee`, `kmod-rtl8821ae` | drivers for 2.4 and 5 GHz |
| 3 | `wireless-regdb`, `iw` | country rules, diagnostics |

### USB modems

| # | Package | What for |
|---|---|---|
| 1 | `usb-modeswitch` | switches a modem out of the storage mode |
| 2 | `kmod-usb-net-cdc-ether`, `kmod-usb-net-rndis` | HiLink, RNDIS, Android |
| 3 | `kmod-usb-net-cdc-ncm`, `kmod-usb-net-huawei-cdc-ncm`, `comgt-ncm`, `luci-proto-ncm` | NCM mode |
| 4 | `kmod-usb-net-qmi-wwan`, `uqmi`, `luci-proto-qmi` | QMI mode |
| 5 | `kmod-usb-net-cdc-mbim`, `umbim`, `luci-proto-mbim` | MBIM mode |
| 6 | `kmod-usb-serial-option`, `comgt`, `luci-proto-3g` | PPP mode, old 3G |

### USB storage

| # | Package | What for |
|---|---|---|
| 1 | `kmod-usb-storage`, `kmod-fs-ext4`, `kmod-fs-vfat`, `block-mount` | USB sticks and disks with ext4 and FAT32 |
| 2 | `usbutils` | the command `lsusb` |

### Other

| # | Package | What for |
|---|---|---|
| 1 | `unzip` | unpacks ZIP |
| 2 | `zram-swap` | compressed memory instead of a swap file |
| 3 | `apk-mbedtls` | package manager |
| 4 | `dropbear`, `uclient-fetch` | SSH, downloads (`wget`) |

## Can be added

In LuCI: System → Software, update the lists, find the package by name, install it. Or over SSH:

```sh
apk update
apk add luci-app-amneziawg
```

- **No internet:** the same packages are in `…_packages.zip` of the release, the command is in its [notes](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).
- **After a firmware update** install the packages again. The settings stay.
- **Programs and modules from other sites**, even for MIPS, do not work on this processor: it needs its own build.
- What was tested on the router and the limits: [table](../README.en.md#what-works). Sources: [links](../README.en.md#packages-and-their-sources).
- Russian texts for the pages: `luci-i18n-<name>-ru`.

### DPI bypass and proxies

| # | Package | What for |
|---|---|---|
| 1 | `luci-app-zapret2` | zapret2: DPI bypass without a VPN, [how to](zapret2.en.md) |
| 2 | `podkop`, `luci-app-podkop` | Podkop: VLESS with REALITY by lists |
| 3 | `wireproxy-awg` | proxy over AmneziaWG, slow |
| 4 | `tailsocks` | proxy through Tailscale, very slow, [how to](tailscale.en.md#tailsocks) |

### VPN

| # | Package | What for |
|---|---|---|
| 1 | `luci-app-amneziawg` | AmneziaWG, page Services → AmneziaWG |
| 2 | `luci-proto-wireguard` | WireGuard |
| 3 | `luci-app-openvpn`, `openvpn-mbedtls` | OpenVPN |
| 4 | `xl2tpd` | L2TP |
| 5 | `tailscale` | Tailscale and Headscale, [how to](tailscale.en.md) |
| 6 | `ppp-mod-pptp` | PPTP |
| 7 | `luci-proto-sstp` | SSTP, does not check the certificate of the server |
| 8 | `kmod-tun` | virtual interface for other programs |

### iPhone as a modem

| # | Package | What for |
|---|---|---|
| 1 | `kmod-usb-net-ipheth`, `usbmuxd` | driver and the "Trust" step, [how to](usb-modems.en.md#iphone) |
| 2 | `libimobiledevice-utils` | pairing by hand, if there is no network |

### DNS

| # | Package | What for |
|---|---|---|
| 1 | `luci-app-https-dns-proxy` | DNS over HTTPS |
| 2 | `stubby` | DNS over TLS |
| 3 | `dnsmasq-full` | `dnsmasq` with `nftset`, needed for routes by site |

### Routes and speed

| # | Package | What for |
|---|---|---|
| 1 | `luci-app-pbr` | routes by site and address |
| 2 | `luci-app-wan-shaper` | upload limit in the switch, [how to](wan-shaper.en.md) |
| 3 | `luci-app-sqm` | SQM/QoS up to 50 Mbit/s, switch hardware NAT off |

### IPTV

| # | Package | What for |
|---|---|---|
| 1 | `igmpproxy` | IPTV by multicast |
| 2 | `luci-app-udpxy` | IPTV over HTTP |

### Other

| # | Package | What for |
|---|---|---|
| 1 | `luci-app-wired-8021x` | 802.1X by cable, [how to](wired-8021x.en.md) |
| 2 | `luci-app-p910nd` | USB printer |
| 3 | `kmod-usb-acm` | USB devices with a serial port (`ttyACM`) |
| 4 | `curl` | downloads |
| 5 | `ip-full` | full version of the command `ip` |
