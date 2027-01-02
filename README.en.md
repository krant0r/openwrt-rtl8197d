# OpenWrt 25.12 for Realtek RTL8197D (Beeline Smart Box One and Smart Box N300)

[![Latest release](https://img.shields.io/github/v/release/krant0r/openwrt-rtl8197d?label=)](https://github.com/krant0r/openwrt-rtl8197d/releases/latest)

[Русская версия](README.md)

This repository contains the sources, patches, custom packages and helper scripts for an OpenWrt 25.12 port to routers based on the Realtek RTL8197D / RTL8197DL SoC with a Lexra RLX5281 CPU.

<img src="docs/images/luci-status.en.png" alt="LuCI status page on the Smart Box One" width="480">

## Contents

- [Supported devices](#supported-devices)
  - [Radar detection (DFS)](#radar-detection-dfs)
  - [If the router freezes](#if-the-router-freezes)
- [What works](#what-works)
  - [VPN speed](#vpn-speed)
- [Packages and their sources](#packages-and-their-sources)
- [Features](#features)
- [Repository layout](#repository-layout)
- [Build from source](#build-from-source)
  - [Third-party packages, a guide for people and LLMs](docs/building-packages.en.md)
- [Smart Box One bootloaders](#smart-box-one-bootloaders)
- [Flashing](#flashing)
  - [Smart Box One](#smart-box-one)
  - [Smart Box N300](#smart-box-n300)
  - [Where the packages come from](#where-the-packages-come-from)
- [GitHub Actions](#github-actions)
- [Credits / References](#credits--references)
- [License](#license)

## Supported devices

| # | Device | SoC | CPU | RAM / flash | Wi-Fi |
|---|---|---|---|---|---|
| 1 | Beeline Smart Box One | Realtek RTL8197DL | Lexra RLX5281, MIPS-I big-endian, soft-float | 64 MiB DDR2 / 16 MiB SPI-NOR | RTL8192ER 2.4 GHz and RTL8812AR-VN 5 GHz |
| 2 | Beeline Smart Box N300 | Realtek RTL8197D | Lexra RLX5281, MIPS-I big-endian, soft-float | 64 MiB DDR2 / 16 MiB SPI-NOR | RTL8192CE 2.4 GHz |

**5 GHz Wi-Fi: 802.11a/n only, up to 40 MHz.** This is a limit of the RTL8812AR-VN chip, the stock firmware has it too. There is no 802.11ac and no 80 MHz.

- Use `HT20` or `HT40`. The link rate is up to 300 Mbit/s.
- Do not set `VHT80`: the access point is visible but goes away when the first 802.11ac client connects.
- Channels for an access point with the default country RU: 36–64, 132–140 and 149–165; channels 140 and 165 with 20 MHz only. Channels 36, 52, 132, 140, 149 and 165 are tested. Channels 100–128 are not allowed in Russia.
- If the router is not in Russia, choose your country in the Wi-Fi settings of both radios: the list of channels changes.
- 802.11ac and ax phones and laptops connect in 802.11n mode.

**Transmit power is not reduced for RU.** The country sets the list of channels only. The chips transmit with the power of the factory calibration, whatever the country is. The driver does not know it in dBm, so the web interface shows no power and has no setting for it. The Russian rules allow 100 mW on 2.4 GHz and 5150–5350 MHz, and 200 mW on 5650–5850 MHz.

RLX5281 does not implement the unaligned load/store instructions `lwl`, `lwr`, `swl` and `swr`, and it has no `rdhwr`. The toolchain and the kernel emulation path are built around that restriction.

The base OpenWrt commit is `c1ce215cbc36b0ce9ba2c4f73a7860f83d441406` (OpenWrt 25.12.7). The kernel is Linux 6.18.71. Images and packages: [releases](https://github.com/krant0r/openwrt-rtl8197d/releases).

### Radar detection (DFS)

Weather and military radars share a part of the 5 GHz channels, 52–64 and 100–144. To keep Wi-Fi from disturbing them, many countries require the router to listen on such a channel for at least a minute first, and to move to another one when it hears a radar. This function is called DFS. It does not detect people or movement in a room, and it does not improve speed or range.

**Our driver has no DFS.** What this means:

- The simplest choice is channel 36–48 or 149–165, if your country allows it: no radar detection is needed there.
- With the country RU channels 52–64 and 132–140 work, but the router does not notice a radar and does not change the channel. Do not use them near an airport or a weather station.
- In countries that require DFS, most of Europe for example, these channels are not offered.

### If the router freezes

A hardware watchdog always runs in the firmware. It restarts the router by itself:

- after a kernel crash in a few seconds;
- when the router is completely frozen and does not even answer ping, in about 11 minutes, no need to touch the power.

If only one program is frozen, the watchdog does nothing.

## What works

State of the [latest release](https://github.com/krant0r/openwrt-rtl8197d/releases/latest) on a Smart Box One with the D-Link bootloader. The N300 was not tested here.

✅ tested on the router, 🧪 built but not fully tested, 🚫 not planned, ❌ not possible.

⚡ a separate block of the chip does the work and the CPU is almost free. Without this sign the CPU does everything.

| # | | Function | Details | Limits |
|---|---|---|---|---|
|  |  | **Internet and network** |  |  |
| 1 | ✅ | ⚡ WAN over a cable, DHCP | 95 Mbit/s both ways |  |
| 2 | ✅ | ⚡ PPPoE | 94 Mbit/s both ways, offloaded |  |
| 3 | ✅ | ⚡ Hardware NAT | on by default | IPv4 between wired ports only; about 1 of 1000 foreign packets passes the firewall if it hits a port that an offloaded connection is using |
| 4 | ✅ | Internet over Wi-Fi (WISP) | 2.4 GHz client, returns by itself after a break | no hardware NAT over Wi-Fi |
| 5 | ✅ | Backup internet | cable first, Wi-Fi as a backup, switches in 1–6 s |  |
| 6 | ✅ | ⚡ Access point behind another router | no NAT, the network of the main router, 94 and 97 Mbit/s | set up by hand: WAN port into `br-lan`, own DHCP off |
| 7 | ✅ | 802.1X over a cable (`wired-8021x`) | package with a LuCI page; the router logs in to the network of a provider or an office through WAN, and a LAN port opens only after a RADIUS login; without a login or with a wrong password the port is closed, after the login 11.9 MB/s; [how to](docs/wired-8021x.en.md) | needs your own RADIUS server; the first device opens the port for everything behind it; do not protect the port you manage the router through; PEAP is tested on the router, the other methods only in containers; no bridges with VLAN filtering |
| 8 | ✅ | Firewall | all ports closed from outside: IPv4, and all 65535 TCP ports over IPv6 | see hardware NAT; devices at home answer to an IPv6 ping from outside |
| 9 | ✅ | IPv6 | DHCPv6 with a network for the clients, 87 Mbit/s both ways, CPU 54–70% | in software: the chip has no IPv6 tables |
| 10 | ✅ | ⚡ Guest network, WAN over VLAN | WAN in VLAN 20 with hardware NAT: 94 Mbit/s both ways, CPU 13%, a separate MAC on the VLAN works too; guest VLAN: none of 3956 foreign packets got into the home network | guests do not use hardware NAT |
| 11 | ✅ | IPTV: `igmpproxy`, `udpxy` | packages; a test stream of 10 Mbit/s arrived without loss, CPU 33% | right after `igmpproxy` starts, the first channel loses one second; `udpxy` needs a firewall rule that accepts UDP to 224.0.0.0/4; not tested with real IPTV |
| 12 | ✅ | SQM/QoS | packages, CAKE queue | up to about 50 Mbit/s, then the CPU is the limit; hardware NAT must be off, its traffic bypasses the queue |
| 13 | ✅ | ⚡ Upload limit in the switch (`wan-shaper`) | package with a LuCI page; works with hardware NAT: a limit of 20 Mbit/s gives 19.7, ping under load 8–9 ms instead of 8–91, CPU up to 19%; [how to](docs/wan-shaper.en.md) | upload only, the download is not limited; one queue for the whole port, no fair share between devices; ping 25–35 ms at 5 Mbit/s; not together with SQM on one port |
| 14 | ✅ | DNS over HTTPS (`https-dns-proxy`) and TLS (`stubby`) | packages | `stubby` must be set in the DNS settings after the installation; TLS takes about 2 MB (OpenSSL); `https-dns-proxy` changes the DNS settings and may conflict with Podkop |
| 15 | ✅ | Routing by site and address (`pbr`, `dnsmasq-full`) | packages, tested by address and by site name: one site over the cable, the rest over Wi-Fi | with the internet over Wi-Fi, set its interface, for example `wwan`, instead of `wan` in the `pbr` settings; `dnsmasq-full` replaces `dnsmasq` by itself, built without DNSSEC |
| 16 | ✅ | Port forwarding with socat | in the image; installation and forwarding with `fork`, two connections in a row, verified on the router; the service is off, a configuration example is in `/etc/config/socat`; forwarding to where the firewall cannot reach: another port of the router itself, TCP↔UDP, into a UNIX socket | no SSL: socat does TLS only with OpenSSL (1.8 MB), it cannot use the mbedTLS of the firmware; classic WAN→LAN is faster and better done by a firewall rule |
|  |  | **Wi-Fi** |  |  |
| 17 | ✅ | 5 GHz access point | 802.11a/n, HT40, 300 Mbit/s, up to 7.7 MB/s from the internet, WPA2 and WPA3 | channels 36, 52, 132, 140, 149, 165 tested; the CPU limits the speed |
| 18 | ❌ | 802.11ac, 80 MHz |  | the chip cannot do it |
| 19 | ✅ | 2.4 GHz access point | HT20 and HT40, WPA2 and WPA3 | some laptops fail with WPA3, use WPA2; one own network only |
| 20 | ✅ | Repeater on 2.4 GHz | client and access point at the same time | the other network sets the channel; while it is missing, the own 2.4 GHz access point is off |
| 21 | ✅ | Repeater on 5 GHz | client and access point at the same time, up to 6.2 MB/s through a phone | the other network sets the channel; while it is missing, the own 5 GHz access point is off |
| 22 | ✅ | Mesh (802.11s) on 2.4 or 5 GHz together with access points on both bands | WPA3 (SAE); the mesh and an access point work on the same radio, all in one LAN; the peer was a computer with an Atheros card. From the mesh to a cable: 9.4 MB/s on 2.4 GHz, 5.8 MB/s on 5 GHz (the peer could only do 20 MHz). No loss with the mesh and the access point loaded at once, 9.6 and 10.0 MB/s in total | set the channel to a number, the mesh does not start with `auto`; a mesh and a connection to another Wi-Fi do not work on one radio at the same time; one access point and one mesh per radio; they share the speed; more than one peer is not tested |
| 23 | ✅ | Wi-Fi login by user name (802.1X, WPA2 and WPA3-Enterprise) | with a FreeRADIUS server, methods PEAP and TTLS; a wrong password is refused | needs your own RADIUS server; tested on 2.4 GHz; no 192-bit mode |
| 24 | ✅ | ⚡ Wi-Fi encryption | the Wi-Fi chip does AES (CCMP) for WPA2 and WPA3 | the CPU does GCMP and CCMP-256 |
| 25 | ✅ | Recovery after a Wi-Fi failure | `wifi-recover` restarts the radio, the router only as a last resort |  |
| 26 | 🧪 | Wi-Fi calibration repeated when the chip warms up | 2.4 and 5 GHz; tested under load on 2.4 GHz | on 5 GHz tested with a lowered threshold only; the gain in speed is not measured |
| 27 | 🧪 | Sleeping phones | frames for all clients are kept until they wake up | not tested with a real sleeping phone |
| 28 | 🚫 | Radar detection (DFS) | keeps Wi-Fi from disturbing weather and military radars on channels 52–64 and 100–144; [details](#radar-detection-dfs) | the driver has none; it could be added, but there is little use: channels 36–48 and 149–165 work without it |
|  |  | **VPN** |  |  |
| 29 | ✅ | AmneziaWG | package with a LuCI page: the key from a `.vpn` or `.conf` file, the whole internet or only chosen networks through the tunnel, access to the router from the VPN; 1.9–2.0 MB/s down, 1.9–2.0 MB/s up, CPU 93–100% | the CPU limits the speed; 9–10 Mbit/s over 2.4 GHz Wi-Fi and a distant server |
| 30 | ✅ | Podkop | packages; VLESS with REALITY and Vision: 1.5 MB/s down, 1.3–1.5 MB/s up, CPU 50–85% | TCP only; DNS does not answer for some seconds while it starts |
| 31 | ✅ | [zapret2](https://github.com/bol-van/zapret2) | package with a LuCI page; the original by its author, version 1.0.9; the page can search for a strategy; [how to](docs/zapret2.en.md). With a real provider a laptop behind the router opened YouTube, Instagram and X, without zapret2 they did not open. Hardware NAT stays on: 94 Mbit/s, CPU up to 12% | off by default, the strategy depends on the provider; some of the found ones do not work with every site and browser; about 40 new HTTPS connections per second instead of more than 300; IPv4 only; video and QUIC not tested |
| 32 | ✅ | `wireproxy-awg` | package, SOCKS5 and HTTP proxy over AmneziaWG; 0.09 MB/s, CPU 100% | very slow and takes 5 MB, better use AmneziaWG |
| 33 | ✅ | Tailscale | package; login through a Headscale server of your own, direct connection, exit node for the router itself, access to the router and LuCI from the Tailscale network; 0.17 MB/s down, 0.27 MB/s up, CPU 70–85%; [how to](docs/tailscale.en.md) | slow, better use WireGuard; no page in LuCI; takes 5 MB of flash and about 20 MB of memory; an exit node for the devices at home is not tested |
| 34 | ✅ | tailsocks | package, SOCKS5 and HTTP proxy through a Tailscale exit node; 0.04–0.12 MB/s down, 0.02 MB/s up, CPU 100%; [how to](docs/tailscale.en.md#tailsocks) | very slow: a page opens in 2–17 s, the first request fails sometimes; takes 6 MB of flash; does not fit together with Tailscale |
| 35 | ✅ | WireGuard | package; 2.8–3.0 MB/s down, 2.4–2.8 MB/s up, CPU 98% | reboot after installing the package |
| 36 | ✅ | L2TP | package; 4.0 MB/s down, 5.5 MB/s up, CPU 97% | tested without encryption, IPsec not tested; reboot after installing |
| 37 | ✅ | PPTP | package; 2.5 MB/s down, 2.9 MB/s up, CPU 98% | its encryption (MPPE) was broken long ago |
| 38 | ✅ | OpenVPN | package; ChaCha20: 0.96 MB/s down, 0.94 MB/s up, CPU 97%; AES-128: 0.52 and 0.60 MB/s, 98% | the CPU does all the encryption, no kernel offload (DCO); tested from the command line, not through LuCI |
| 39 | ✅ | SSTP | package; 0.36 MB/s down, 0.42 MB/s up, CPU 98% | **the server certificate is not verified**, a fake server goes unnoticed; takes about 2 MB (OpenSSL); LuCI shows no address although the tunnel works; reboot after installing |
|  |  | How these five VPNs were measured | one at a time, internet over the cable; without VPN on the same link: 11.9 and 12.1 MB/s, CPU 8% | about half as fast with the internet over 2.4 GHz Wi-Fi |
|  |  | **USB** |  |  |
| 40 | ✅ | USB drive | ext4, reads 18 MB/s, writes 13 MB/s |  |
| 41 | ✅ | USB modems | a ZTE MF823 (Qualcomm MDM9215) works; [list of modems and chips](docs/usb-modems.en.md). The drivers are in the image, the interface `modem` is ready for modems with DHCP | the other models of the list, and the ready interface with a real modem, are not tested; an iPhone needs [two packages](docs/usb-modems.en.md#iphone) |
| 42 | 🧪 | iPhone as a modem | packages; they use mbedTLS, which is in the firmware already, no OpenSSL: 0.3 MB of flash and 2 MB of memory; [how to](docs/usb-modems.en.md#iphone) | the programs and the driver start on the router, not tested with a real iPhone |
| 43 | 🧪 | Modem page: signal, SMS, bands | a separate package of its author [fildunsky/luci-app-5gmodem](https://github.com/fildunsky/luci-app-5gmodem), the lite edition installs and works with our drivers; [how to](docs/usb-modems.en.md#a-modem-page-in-luci) | **uses 20% of the CPU even without a modem**; takes 3 MB of flash and 6 MB of memory; not tested with a real modem |
| 44 | 🧪 | USB printer (`p910nd`) | package with a LuCI page | not tested with a real printer |
| 45 | ✅ | Packages on a USB drive (extroot) | the router starts without the drive too; [how to](docs/smartbox-one.md#пакеты-и-настройки-на-флешке) (in Russian) | the drive holds the passwords of the router; `sysupgrade` with it not tested |
|  |  | **System** |  |  |
| 46 | ✅ | Web interface LuCI | Russian and English |  |
| 47 | ✅ | Update with `sysupgrade` | keeps the settings |  |
| 48 | ✅ | Packages with `apk` | own signed repository for every build | about 7 MB free, not enough for all packages at once, use a USB drive for that |
| 49 | ✅ | `unzip` | in the image; an archive was downloaded and unpacked on the router | the list of files (`unzip -l`) shows names in Cyrillic as `?`, they are unpacked correctly |
| 50 | ✅ | Exact time (NTP) | error about 0.01 s | no clock of its own: after power-on the time is wrong until there is internet |
| 51 | ✅ | MAC and Wi-Fi calibration | own values from the flash |  |
| 52 | ✅ | Factory reset with the button | hold it for 10 s; the router restarts and is back after 1.5 min; the MAC addresses and the Wi-Fi calibration stay | a short press only restarts the router |
| 53 | ✅ | ⚡ Watchdog | restarts a frozen router by itself, after a kernel panic in a few seconds | a completely frozen router takes about 11 minutes; the reason of a crash is not kept |
| 54 | ❌ | Hardware encryption for VPN and TLS | the CPU does AES; [how it was tested](docs/building-packages.en.md#test-a-hardware-block) | the chip has no encryption block, other Realtek chips do |
| 55 | 🧪 | Images for the Sercomm bootloader |  | tested on a PC only |
| 56 | ✅ | Images for the MouseBOOT v4 bootloader | [how to install (Russian)](docs/smartbox-one.md#загрузчик-mouseboot-v4) | the installation from the page of the bootloader is tested on a router, the update from OpenWrt only in an emulator of the board |
| 57 | 🧪 | Images for the MouseBOOT v5 bootloader | [how to install (Russian)](docs/smartbox-one.md#загрузчик-mouseboot-v5) | not tested on a router. The format was checked with the code of its author, the start in an emulator of the board. About 6 MB are left for settings and packages |

### VPN speed

In Mbit/s, from fast to slow. The CPU limits the speed. Without a VPN the router reaches 95 Mbit/s.

| # | VPN | Down | Up | Notes |
|---|---|---|---|---|
| 1 | L2TP | 32 | 44 | no encryption |
| 2 | WireGuard | 22–24 | 19–22 | the fastest with strong encryption |
| 3 | PPTP | 20 | 23 | the encryption was broken long ago |
| 4 | AmneziaWG | 15–16 | 15–16 | gets around blocking, all traffic of a device |
| 5 | Podkop (VLESS, REALITY) | 12 | 10–12 | gets around blocking, TCP only |
| 6 | OpenVPN, ChaCha20 | 7.7 | 7.5 |  |
| 7 | OpenVPN, AES-128 | 4.2 | 4.8 |  |
| 8 | SSTP | 2.9 | 3.4 | the server certificate is not verified |
| 9 | Tailscale | 1.3 | 2.1 | needs no public address; good for reaching the router from far away |
| 10 | `wireproxy-awg` | 0.7 | not measured | proxy |
| 11 | tailsocks | 0.3–0.9 | 0.2 | proxy |

L2TP, WireGuard, PPTP, AmneziaWG, OpenVPN and SSTP were measured by cable under the same conditions. The others were measured separately, Tailscale and tailsocks with the internet over 2.4 GHz Wi-Fi, so the comparison with them is approximate.

## Packages and their sources

**[What is in the firmware and what can be added](docs/packages.en.md)**: separate lists. Here are links to the sources of the main things built together with the firmware. "Package" means that it is installed with `apk` or LuCI. Exact versions: [build list](configs/github-build.packages) and [OpenWrt feeds](configs/feeds.buildinfo).

| # | Package | Purpose | Where | Sources |
|---|---|---|---|---|
| 1 | `luci` | web interface | in the image | [github.com/openwrt/luci](https://github.com/openwrt/luci) |
| 2 | `wpad` (hostapd, wpa_supplicant) | Wi-Fi and 802.1X | in the image | [w1.fi/cgit/hostap](https://w1.fi/cgit/hostap/) |
| 3 | `dnsmasq`, `dnsmasq-full` | DNS and DHCP | `dnsmasq` in the image, `dnsmasq-full` as a package | [thekelleys.org.uk/dnsmasq](https://thekelleys.org.uk/dnsmasq/) |
| 4 | `firewall4` | firewall | in the image | [github.com/openwrt/firewall4](https://github.com/openwrt/firewall4) |
| 5 | `ppp` | PPPoE, PPTP, L2TP | in the image | [github.com/ppp-project/ppp](https://github.com/ppp-project/ppp) |
| 6 | `unzip` | unpacks ZIP | in the image | [infozip.sourceforge.net/UnZip.html](https://infozip.sourceforge.net/UnZip.html) |
| 7 | `zapret2` | DPI bypass | package | [github.com/bol-van/zapret2](https://github.com/bol-van/zapret2) |
| 8 | `podkop` | routing by lists through a proxy | package | [github.com/itdoginfo/podkop](https://github.com/itdoginfo/podkop) |
| 9 | `kmod-amneziawg` | AmneziaWG kernel module | package | [github.com/amnezia-vpn/amneziawg-linux-kernel-module](https://github.com/amnezia-vpn/amneziawg-linux-kernel-module) |
| 10 | `amneziawg-tools` | AmneziaWG tools | package | [github.com/amnezia-vpn/amneziawg-tools](https://github.com/amnezia-vpn/amneziawg-tools) |
| 11 | `luci-proto-amneziawg` | AmneziaWG protocol in LuCI | package | [github.com/karen07/amneziawg-openwrt-package](https://github.com/karen07/amneziawg-openwrt-package) |
| 12 | `wireproxy-awg` | proxy over AmneziaWG | package | [github.com/artem-russkikh/wireproxy-awg](https://github.com/artem-russkikh/wireproxy-awg) |
| 13 | `tailscale` | Tailscale and Headscale | package | [github.com/tailscale/tailscale](https://github.com/tailscale/tailscale) |
| 14 | `tailsocks` | proxy through Tailscale | package | [github.com/ItalyPaleAle/tailsocks](https://github.com/ItalyPaleAle/tailsocks) |
| 15 | `wireguard-tools` | WireGuard | package | [github.com/WireGuard/wireguard-tools](https://github.com/WireGuard/wireguard-tools) |
| 16 | `openvpn-mbedtls` | OpenVPN | package | [github.com/OpenVPN/openvpn](https://github.com/OpenVPN/openvpn) |
| 17 | `xl2tpd` | L2TP | package | [github.com/xelerance/xl2tpd](https://github.com/xelerance/xl2tpd) |
| 18 | `sstp-client` | SSTP | package | [gitlab.com/sstp-project/sstp-client](https://gitlab.com/sstp-project/sstp-client) |
| 19 | `https-dns-proxy` | DNS over HTTPS | package | [github.com/aarond10/https_dns_proxy](https://github.com/aarond10/https_dns_proxy) |
| 20 | `stubby`, `getdns` | DNS over TLS | package | [github.com/getdnsapi/stubby](https://github.com/getdnsapi/stubby) |
| 21 | `pbr` | routing by site and address | package | [github.com/mossdef-org/pbr](https://github.com/mossdef-org/pbr) |
| 22 | `igmpproxy` | IPTV | package | [github.com/pali/igmpproxy](https://github.com/pali/igmpproxy) |
| 23 | `udpxy` | IPTV | package | [github.com/pcherenkov/udpxy](https://github.com/pcherenkov/udpxy) |
| 24 | `sqm-scripts` | SQM/QoS | package | [github.com/tohojo/sqm-scripts](https://github.com/tohojo/sqm-scripts) |
| 25 | `usb-modeswitch` | USB modems | in the image | [www.draisberghof.de/usb_modeswitch](https://www.draisberghof.de/usb_modeswitch/) |
| 26 | `uqmi` | USB modems | in the image | [github.com/openwrt/uqmi](https://github.com/openwrt/uqmi) |
| 27 | `umbim` | USB modems in the MBIM mode | in the image | [github.com/openwrt/umbim](https://github.com/openwrt/umbim) |
| 28 | `comgt-ncm` | USB modems in the NCM mode | in the image | [github.com/openwrt/openwrt](https://github.com/openwrt/openwrt/tree/main/package/network/utils/comgt) |
| 29 | `usbmuxd` | iPhone as a USB modem | package | [github.com/libimobiledevice/usbmuxd](https://github.com/libimobiledevice/usbmuxd) |
| 30 | `libimobiledevice-utils` | pairing with an iPhone | package | [github.com/libimobiledevice/libimobiledevice](https://github.com/libimobiledevice/libimobiledevice) |
| 31 | `p910nd` | USB printer | package | [sourceforge.net/projects/p910nd](https://sourceforge.net/projects/p910nd/) |
| 32 | `curl` | downloads, needed by zapret2 | package | [github.com/curl/curl](https://github.com/curl/curl) |
| 33 | `wan-shaper`, `wired-8021x` | upload limit, 802.1X over a cable | package | this repository: [wan-shaper](package/wan-shaper), [wired-8021x](package/network/services/wired-8021x) |

## Features

- OpenWrt 25.12.7 with Linux 6.18.71.
- Native Lexra toolchain: binutils 2.45.1, GCC 15.2.0 and musl, plus Go and Rust patches for RLX5281. Generated code is checked for `lwl`/`lwr`/`swl`/`swr`.
- 5-port DSA switch driver (`kmod-rtl8196e-dsa`) for `lan1`–`lan4` and `wan`: hardware VLAN, FDB, MIB counters, mirroring, IGMP MDB, pause and EEE, ingress policer, storm control, and `BMCR_PDOWN` so `ip link set <port> down` powers the PHY down.
- `kmod-rtl8196e-dsa` is built into the images and autoloaded. The same module is also published as a separate `.apk`.
- ASIC hardware NAT. Measured: 94–95 Mbit/s both ways, CPU load 3–10%.
- Mainline `mac80211` / `rtlwifi` support, including RTL8192EE fixes for big-endian MIPS and AP mode.
- Optional `podkop-vlessd`: a C11 VLESS client, plus the LuCI application from the podkop packages. It is not part of the default image. Limits of this client:
  - TCP only, over TLS or REALITY. UDP to the listed addresses is rejected, not proxied.
  - It does not verify certificates. Without REALITY the link must have `allowInsecure=1`, and then anybody on the path can pose as the server. Prefer REALITY.
  - Plain UDP DNS upstream only (`dns_type` `udp`), no DoH or DoT.
  - One proxy section. Exclusion and block sections, `routing_excluded_ips`, WebSocket and gRPC are refused with a message in the log. `urltest` uses the first server.
  - The cryptography is its own code. It passes public test vectors but has had no independent audit and is not hardened against cache timing.
- Smart Box One images for the Sercomm, D-Link DIR-815/AC, MouseBOOT v4 and v5 bootloaders, Realtek `cs6c` images for the N300. `sysupgrade` images for both devices.

## Repository layout

```
README.md, README.en.md   Russian and English documentation
LICENSE                   GPL-2.0-only
scripts/
  setup-openwrt.sh        clone the pinned OpenWrt commit, overlay sources, patch and install feeds
  prepare-toolchain.sh    build the Lexra toolchain
  build.sh                build the target, kmod-rtl8196e-dsa, sysupgrade and factory images
  check-imem.py           every function of the I-MEM list is in the I-MEM of the built kernel
  check-lexra.sh          scan built ELF files for lwl/lwr/swl/swr
  check-images.py         check the finished images
  collect-images.sh       Smart Box One files with clear names, by bootloader
  publish-feed.sh         package repository on GitHub Pages
  smartbox-flash.py       MAC, calibration and a full flash image on your own PC
  make-factory-images.sh  rebuild images from an already compiled tree
  number-tables.py        row numbers in the tables of the documentation
docker/
  Dockerfile              build environment
  build-package.sh        build single packages
  hwprobe/                example of a hardware block test
target/linux/rtl8197d/    target, DTS, kernel files, image builders
target/linux/generic/     Linux 6.18 generic backports, hacks, pending patches and config
package/                  kmod-rtl8196e-dsa, zapret2, wan-shaper, wired-8021x, wireproxy-awg, tailsocks, podkop, kernel and Wi-Fi patches
toolchain/                Lexra patches for binutils, GCC 15 and musl
feeds-overlay/packages/   Lexra patches for Go, Rust and a few packages
patches/                  diffs against the pinned OpenWrt commit and feed commits
configs/                  pinned commits, feeds and build configurations
docs/                     guides, package lists, DSA design / test matrix
.github/workflows/build.yml  checks, Smart Box One images and packages
public-key.pem            public key of the package repository
```

`patches/openwrt/0001-openwrt-rtl8197d-base.part*.patch` is the diff of tracked OpenWrt files against `c1ce215c`. It includes the Linux 6.18 updates of generic kernel packaging and the removal of the old 6.12 generic patches.

## Build from source

**Need only one package?** [Building third-party packages](docs/building-packages.en.md): a Dockerfile, ready commands, tests in an emulator and on the router, tests of hardware blocks. The page is also written for LLM agents: give the agent the link. Below is the build of the whole firmware.

Host packages are the usual OpenWrt build dependencies: `build-essential`, `clang`, `flex`, `bison`, `gawk`, `gettext`, `git`, `libncurses-dev`, `libssl-dev`, `python3`, `rsync`, `unzip`, `wget`, `zlib1g-dev`, `file`, `swig`, `time`.

```sh
git clone https://github.com/krant0r/openwrt-rtl8197d.git
cd openwrt-rtl8197d
scripts/setup-openwrt.sh
scripts/prepare-toolchain.sh
scripts/build.sh
```

`scripts/setup-openwrt.sh` clones OpenWrt at the commit in `configs/openwrt-commit.txt`, applies `patches/openwrt/0001-openwrt-rtl8197d-base.part*.patch`, copies this repository's `target/`, `package/` and `toolchain/`, checks out the feed commits in `configs/feeds.buildinfo`, applies the feed patches and copies `feeds-overlay/`.

`PROFILE` for `scripts/build.sh`:

- `images` (default): configuration used for the published Smart Box images.
- `smartbox-one` or `smartbox-n300`: the same image configuration. Both devices are selected together.
- `all`: configuration that builds the full package set.

Images appear under `openwrt/bin/targets/rtl8197d/generic/`.

Factory formats are produced by `target/linux/rtl8197d/image/Makefile` and the Python helpers next to it (`mkcs6c.py`, `mksercomm.py`, `mkbeeline.py`, `mkdir815ac.py`). `scripts/make-factory-images.sh` reruns that image step.

After a build, `scripts/check-lexra.sh` disassembles kernel modules and shared libraries and fails if `lwl`, `lwr`, `swl` or `swr` is present.

## Smart Box One bootloaders

OpenWrt works with three bootloaders. There is no need to change yours, but each one has its own files: **an image for another bootloader does not start**. [How to find out which one you have](docs/smartbox-one.md#какой-загрузчик-стоит) (all guides linked here are in Russian).

| # | | Sercomm | D-Link DIR-815/AC | MouseBOOT v4 |
|---|---|---|---|---|
| 1 | Where it is found | factory one, with the Beeline firmware | with the D-Link firmware | with the unofficial Keenetic port |
| 2 | OpenWrt images tested | 🧪 on a PC only | ✅ on the router | ✅ installation on a router, update in an emulator |
| 3 | Bootloader itself | 128 KB, with the MAC and the calibration inside | 64 KB | 64 KB |
| 4 | Separate factory recovery | **3584 KB (3.5 MB)** | none, the recovery page is in the bootloader | none, the recovery page is in the bootloader |
| 5 | MAC, settings, reserved | 640 KB | 128 KB | 256 KB |
| 6 | **Used in total, of 16 MB** | **4352 KB (4.25 MB)** | **192 KB (0.2 MB)** | **320 KB (0.3 MB)** |
| 7 | **Left for OpenWrt** | **11.75 MB** | **15.8 MB** | **15.7 MB** |
| 8 | Of that taken by the firmware | 7.9 MB | 7.9 MB | 7.9 MB |
| 9 | **Free for packages and settings**, calculated | **about 3.9 MB** | **about 7.9 MB** | **about 7.8 MB** |
| 10 | Recovery in a browser | no page on a button; if the firmware is damaged, it starts the factory recovery on `192.168.1.1` by itself | `192.168.0.1`, hold Reset for 25 seconds at power on | `192.168.1.1`, hold Reset at power on |
| 11 | Flash backup from a browser | no | no | yes, by partition |
| 12 | Checked at start | kernel and rootfs | kernel | header only |
| 13 | Damage found after the start | already checked by the bootloader | `fwcheck` checks the kernel and the rootfs and writes to the log | `fwcheck` checks the kernel and the rootfs and writes to the log |
| 14 | MAC and Wi-Fi calibration | taken automatically | write them to the `MAC` partition yourself | `MAC` partition, as with D-Link |
| 15 | First installation | `…_sercomm_beeline-web.img` | `…_dlink_emergency.bin`, from the D-Link web interface `…_dlink_sysupgrade.bin` | `…_mouseboot-v4_sysupgrade.bin` |
| 16 | Update from OpenWrt | `…_sercomm_sysupgrade.bin` | `…_dlink_sysupgrade.bin` | `…_mouseboot-v4_sysupgrade.bin` |
| 17 | Guide | [install](docs/smartbox-one.md#заводской-загрузчик-sercomm) | [install](docs/smartbox-one.md#загрузчик-d-link-аварийная-страница) | [install](docs/smartbox-one.md#загрузчик-mouseboot-v4) |

Sercomm leaves less space for OpenWrt because of the separate recovery, not because of the bootloader itself: it is a second small firmware, and the bootloader starts it when the main one is damaged. Its space must not be used. The file system takes about 0.4 MB of the free space for itself.

The [update](docs/smartbox-one.md#обновить-openwrt) is the same for all. How Sercomm and MouseBOOT behave after a failure was tested in an emulator only. MouseBOOT v5 has another flash layout and [its own file](docs/smartbox-one.md#загрузчик-mouseboot-v5), not tested on a router. The releases do not contain the bootloaders.

## Flashing

### Smart Box One

The files are in the [releases](https://github.com/krant0r/openwrt-rtl8197d/releases/latest), the steps in the [guide (Russian)](docs/smartbox-one.md): installation, recovery, MAC and calibration. The [table above](#smart-box-one-bootloaders) shows the file for your bootloader.

Update from OpenWrt: System → Backup / Flash Firmware, the file `…_sysupgrade.bin` for your bootloader. The settings are kept.

### Smart Box N300

This fork publishes no N300 images. [Build them](#build-from-source) or take those of the original project, which do not have the fixes of this fork:

- [sysupgrade](https://cloud.remo-tex.ru/openwrt/25.12-rtl8197d/targets/rtl8197d/generic/openwrt-25.12-snapshot-r0-b5d9aadb-rtl8197d-generic-beeline_smartbox-n300-squashfs-sysupgrade.bin), update from OpenWrt
- [factory, cs6c](https://cloud.remo-tex.ru/openwrt/25.12-rtl8197d/targets/rtl8197d/generic/openwrt-25.12-snapshot-r0-b5d9aadb-rtl8197d-generic-beeline_smartbox-n300-squashfs-factory-cs6c.bin), first installation

Installation and recovery with the Realtek bootloader:

1. Connect the PC to a LAN port and set a static address `192.168.1.2/24`.
2. Hold Reset while powering the router on, about 5–10 seconds, until the Realtek TFTP recovery answers on `192.168.1.6`.
3. Upload the `factory-cs6c.bin` image in binary mode:

```sh
tftp 192.168.1.6
binary
put openwrt-25.12-snapshot-r0-b5d9aadb-rtl8197d-generic-beeline_smartbox-n300-squashfs-factory-cs6c.bin
```

4. Wait for the flash write and reboot. The default LAN address is `192.168.1.1`.

**Do not flash a `cs6c` image to the Smart Box One:** it is written from 0x10000, over the calibration data and settings of the D-Link layout or over the Sercomm bootloader.

### Where the packages come from

Images built by `.github/workflows/build.yml` install packages from GitHub Pages of the same fork, `https://<owner>.github.io/<repository>/<commit>/`. Every build has its own directory (`scripts/publish-feed.sh`), and its indexes are signed with the key in the `APK_PRIVATE_KEY` secret, whose public part is `public-key.pem`.

## GitHub Actions

`.github/workflows/build.yml` is the only workflow:

| # | Job | When | What |
|---|---|---|---|
| 1 | `check` | every push to `main`, every pull request | `bash -n`, shellcheck, repository layout, secret scan |
| 2 | `build` | a push to `main` that changes more than the documentation, or the "Run workflow" button | Smart Box One images for all bootloaders and the packages, `scripts/check-lexra.sh` |
| 3 | `publish` | after a good build | packages on GitHub Pages |

N300 images are not built there, use `scripts/build.sh`. Dependabot (`.github/dependabot.yml`) checks the versions of the actions once a week.

## Credits / References

Only projects that were actually cloned or referenced while building this port are listed.

- OpenWrt: [https://github.com/openwrt/openwrt](https://github.com/openwrt/openwrt)
- OpenWrt packages feed: [https://git.openwrt.org/feed/packages.git](https://git.openwrt.org/feed/packages.git)
- LuCI: [https://git.openwrt.org/project/luci.git](https://git.openwrt.org/project/luci.git)
- OpenWrt routing feed: [https://git.openwrt.org/feed/routing.git](https://git.openwrt.org/feed/routing.git)
- OpenWrt telephony feed: [https://git.openwrt.org/feed/telephony.git](https://git.openwrt.org/feed/telephony.git)
- OpenWrt video feed: [https://github.com/openwrt/video](https://github.com/openwrt/video)
- Linux: [https://github.com/torvalds/linux](https://github.com/torvalds/linux)
- leon-wbr/openwrt-totolink-n302r — OpenWrt 25.12 and Linux 6.18 recipe and Lexra toolchain patches: [https://github.com/leon-wbr/openwrt-totolink-n302r](https://github.com/leon-wbr/openwrt-totolink-n302r)
- jnilo1/rtl8196e-linux — Linux 6.18 platform and drivers for RTL819x: [https://github.com/jnilo1/rtl8196e-linux](https://github.com/jnilo1/rtl8196e-linux)
- aerospeedsta/dsl2750u-linux — RLX5281 cache/TLB and big-endian rtlwifi fixes: [https://github.com/aerospeedsta/dsl2750u-linux](https://github.com/aerospeedsta/dsl2750u-linux)
- ADCDS/linux-intelbras-iwe3000n-v1 — RTL819x PCIe host driver: [https://github.com/ADCDS/linux-intelbras-iwe3000n-v1](https://github.com/ADCDS/linux-intelbras-iwe3000n-v1)
- hackpascal/lede-rtl8196c — Realtek target support: [https://github.com/hackpascal/lede-rtl8196c](https://github.com/hackpascal/lede-rtl8196c)
- Vyacheslav-S/openwrt-rtk819 — Realtek SDK OpenWrt tree for RTL819xD: [https://github.com/Vyacheslav-S/openwrt-rtk819](https://github.com/Vyacheslav-S/openwrt-rtk819)
- crackcraft/openwrt-RTL819xD: [https://github.com/crackcraft/openwrt-RTL819xD](https://github.com/crackcraft/openwrt-RTL819xD)
- st1cklett/Beeline-Smartbox-n300vpn: [https://github.com/st1cklett/Beeline-Smartbox-n300vpn](https://github.com/st1cklett/Beeline-Smartbox-n300vpn)
- podkop: [https://github.com/itdoginfo/podkop](https://github.com/itdoginfo/podkop)
- podkop-engine: [https://github.com/podkop-net/podkop-engine](https://github.com/podkop-net/podkop-engine)

## License

GPL-2.0-only, the same license as OpenWrt. See [LICENSE](LICENSE).
