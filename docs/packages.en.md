# Packages

[Русский](packages.md)

Version 0.0.9, Smart Box One. These are the main packages, libraries and other dependencies are installed by themselves. The full list of what is in the firmware, with versions: the file `packages.manifest` in the [release](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).

- [Already in the firmware](#already-in-the-firmware)
- [Can be added](#can-be-added)

## Already in the firmware

Nothing has to be installed.

### Web interface

| Package | What for |
|---|---|
| `luci`, `luci-theme-bootstrap`, `luci-i18n-base-ru` | LuCI, Russian language |
| `luci-app-firewall`, `luci-i18n-firewall-ru` | firewall page |
| `luci-app-package-manager`, `luci-i18n-package-manager-ru` | package installation in LuCI |

### Network

| Package | What for |
|---|---|
| `kmod-rtl8196e-dsa` | switch ports and hardware NAT |
| `firewall4`, `kmod-nft-offload`, `kmod-nft-tproxy` | firewall, NAT offload, base for Podkop |
| `ppp`, `ppp-mod-pppoe`, `luci-proto-ppp` | PPPoE |
| `dnsmasq` | DNS and DHCP |
| `odhcp6c`, `odhcpd-ipv6only`, `luci-proto-ipv6` | IPv6 |
| `kmod-tcp-bbr` | TCP BBR |

### Wi-Fi

| Package | What for |
|---|---|
| `wpad-mesh-mbedtls` | access point, client, WPA2 and WPA3, mesh, 802.1X |
| `kmod-rtl8192ee`, `kmod-rtl8821ae` | drivers for 2.4 and 5 GHz |
| `wireless-regdb`, `iw` | country rules, diagnostics |

### USB modems

| Package | What for |
|---|---|
| `usb-modeswitch` | switches a modem out of the storage mode |
| `kmod-usb-net-cdc-ether`, `kmod-usb-net-rndis` | HiLink, RNDIS, Android |
| `kmod-usb-net-cdc-ncm`, `kmod-usb-net-huawei-cdc-ncm`, `comgt-ncm`, `luci-proto-ncm` | NCM mode |
| `kmod-usb-net-qmi-wwan`, `uqmi`, `luci-proto-qmi` | QMI mode |
| `kmod-usb-net-cdc-mbim`, `umbim`, `luci-proto-mbim` | MBIM mode |
| `kmod-usb-serial-option`, `comgt`, `luci-proto-3g` | PPP mode, old 3G |

### USB storage

| Package | What for |
|---|---|
| `kmod-usb-storage`, `kmod-fs-ext4`, `kmod-fs-vfat`, `block-mount` | USB sticks and disks with ext4 and FAT32 |
| `usbutils` | the command `lsusb` |

### Other

| Package | What for |
|---|---|
| `unzip` | unpacks ZIP |
| `zram-swap` | compressed memory instead of a swap file |
| `apk-mbedtls` | package manager |
| `dropbear`, `uclient-fetch` | SSH, downloads (`wget`) |

## Can be added

In LuCI: System → Software, update the lists, find the package by name, install it. Or over SSH:

```sh
apk update
apk add luci-proto-amneziawg
```

- **No internet:** the same packages are in `…_packages.zip` of the release, the command is in its [notes](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).
- **After a firmware update** install the packages again. The settings stay.
- **Programs and modules from other sites**, even for MIPS, do not work on this processor: it needs its own build.
- What was tested on the router and the limits: [table](../README.en.md#what-works). Sources: [links](../README.en.md#packages-and-their-sources).
- Russian texts for the pages: `luci-i18n-<name>-ru`.

### DPI bypass and proxies

| Package | What for |
|---|---|
| `luci-app-zapret2` | zapret2: DPI bypass without a VPN, [how to](zapret2.en.md) |
| `podkop`, `luci-app-podkop` | Podkop: VLESS with REALITY by lists |
| `wireproxy-awg` | proxy over AmneziaWG, slow |

### VPN

| Package | What for |
|---|---|
| `luci-proto-amneziawg` | AmneziaWG |
| `luci-proto-wireguard` | WireGuard |
| `luci-app-openvpn`, `openvpn-mbedtls` | OpenVPN |
| `xl2tpd` | L2TP |
| `ppp-mod-pptp` | PPTP |
| `luci-proto-sstp` | SSTP, does not check the certificate of the server |
| `kmod-tun` | virtual interface for other programs |

### iPhone as a modem

| Package | What for |
|---|---|
| `kmod-usb-net-ipheth`, `usbmuxd` | driver and the "Trust" step, [how to](usb-modems.en.md#iphone) |
| `libimobiledevice-utils` | pairing by hand, if there is no network |

### DNS

| Package | What for |
|---|---|
| `luci-app-https-dns-proxy` | DNS over HTTPS |
| `stubby` | DNS over TLS |
| `dnsmasq-full` | `dnsmasq` with `nftset`, needed for routes by site |

### Routes and speed

| Package | What for |
|---|---|
| `luci-app-pbr` | routes by site and address |
| `luci-app-wan-shaper` | upload limit in the switch, [how to](wan-shaper.en.md) |
| `luci-app-sqm` | SQM/QoS up to 50 Mbit/s, switch hardware NAT off |

### IPTV

| Package | What for |
|---|---|
| `igmpproxy` | IPTV by multicast |
| `luci-app-udpxy` | IPTV over HTTP |

### Other

| Package | What for |
|---|---|
| `luci-app-wired-8021x` | 802.1X by cable, [how to](wired-8021x.en.md) |
| `luci-app-p910nd` | USB printer |
| `kmod-usb-acm` | USB devices with a serial port (`ttyACM`) |
| `curl` | downloads |
| `ip-full` | full version of the command `ip` |
