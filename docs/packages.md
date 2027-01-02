# Пакеты

[English](packages.en.md)

Для Smart Box One. Здесь основные пакеты, библиотеки и другие зависимости ставятся сами. Полный список того, что стоит в прошивке, с версиями: файл `packages.manifest` в [релизе](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).

- [Уже стоит в прошивке](#уже-стоит-в-прошивке)
- [Можно доустановить](#можно-доустановить)

## Уже стоит в прошивке

Ставить ничего не нужно.

### Веб-интерфейс

| № | Пакет | Для чего |
|---|---|---|
| 1 | `luci`, `luci-theme-bootstrap`, `luci-i18n-base-ru` | LuCI, русский язык |
| 2 | `luci-app-firewall`, `luci-i18n-firewall-ru` | страница firewall |
| 3 | `luci-app-package-manager`, `luci-i18n-package-manager-ru` | установка пакетов из LuCI |

### Сеть

| № | Пакет | Для чего |
|---|---|---|
| 1 | `kmod-rtl8196e-dsa` | порты коммутатора и аппаратный NAT |
| 2 | `firewall4`, `kmod-nft-offload`, `kmod-nft-tproxy` | firewall, ускорение NAT, основа для Podkop |
| 3 | `ppp`, `ppp-mod-pppoe`, `luci-proto-ppp` | PPPoE |
| 4 | `dnsmasq` | DNS и DHCP |
| 5 | `odhcp6c`, `odhcpd-ipv6only`, `luci-proto-ipv6` | IPv6 |
| 6 | `kmod-tcp-bbr` | TCP BBR |
| 7 | `socat` | реле TCP/UDP/UNIX: проброс портов для случаев, которые не покрывает firewall |

### Wi-Fi

| № | Пакет | Для чего |
|---|---|---|
| 1 | `wpad-mesh-mbedtls` | точка, клиент, WPA2 и WPA3, mesh, 802.1X |
| 2 | `kmod-rtl8192ee`, `kmod-rtl8821ae` | драйверы 2,4 и 5 ГГц |
| 3 | `wireless-regdb`, `iw` | правила стран, диагностика |

### USB-модемы

| № | Пакет | Для чего |
|---|---|---|
| 1 | `usb-modeswitch` | переключает модем из режима флешки |
| 2 | `kmod-usb-net-cdc-ether`, `kmod-usb-net-rndis` | HiLink, RNDIS, Android |
| 3 | `kmod-usb-net-cdc-ncm`, `kmod-usb-net-huawei-cdc-ncm`, `comgt-ncm`, `luci-proto-ncm` | режим NCM |
| 4 | `kmod-usb-net-qmi-wwan`, `uqmi`, `luci-proto-qmi` | режим QMI |
| 5 | `kmod-usb-net-cdc-mbim`, `umbim`, `luci-proto-mbim` | режим MBIM |
| 6 | `kmod-usb-serial-option`, `comgt`, `luci-proto-3g` | режим PPP, старые 3G |

### USB-накопители

| № | Пакет | Для чего |
|---|---|---|
| 1 | `kmod-usb-storage`, `kmod-fs-ext4`, `kmod-fs-vfat`, `block-mount` | флешки и диски с ext4 и FAT32 |
| 2 | `usbutils` | команда `lsusb` |

### Остальное

| № | Пакет | Для чего |
|---|---|---|
| 1 | `unzip` | распаковка ZIP |
| 2 | `zram-swap` | сжатая память вместо файла подкачки |
| 3 | `apk-mbedtls` | менеджер пакетов |
| 4 | `dropbear`, `uclient-fetch` | SSH, загрузка файлов (`wget`) |

## Можно доустановить

В LuCI: «Система» → «Менеджер пакетов», обновить списки, найти пакет по имени, установить. Или по SSH:

```sh
apk update
apk add luci-app-amneziawg luci-i18n-amneziawg-ru
```

- **Нет интернета:** те же пакеты лежат в `…_packages.zip` своего релиза, команда есть в его [описании](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).
- **После обновления прошивки** пакеты надо поставить заново. Настройки остаются.
- **Программы и модули с других сайтов**, даже для MIPS, на этом процессоре не работают: ему нужна своя сборка.
- Что проверено на роутере и какие есть ограничения: [таблица](../README.md#что-работает). Исходники: [ссылки](../README.md#пакеты-и-их-исходники).

### Обход DPI и прокси

| № | Пакет | Для чего |
|---|---|---|
| 1 | `luci-app-zapret2`, `luci-i18n-zapret2-ru` | zapret2: обход DPI без VPN, [инструкция](zapret2.md) |
| 2 | `podkop`, `luci-app-podkop`, `luci-i18n-podkop-ru` | Podkop: VLESS с REALITY по спискам |
| 3 | `wireproxy-awg` | прокси через AmneziaWG, медленный |
| 4 | `tailsocks` | прокси через Tailscale, очень медленный, [инструкция](tailscale.md#tailsocks) |

### VPN

| № | Пакет | Для чего |
|---|---|---|
| 1 | `luci-app-amneziawg`, `luci-i18n-amneziawg-ru` | AmneziaWG, страница «Службы» → AmneziaWG |
| 2 | `luci-proto-wireguard` | WireGuard |
| 3 | `luci-app-openvpn`, `luci-i18n-openvpn-ru`, `openvpn-mbedtls` | OpenVPN |
| 4 | `xl2tpd` | L2TP |
| 5 | `tailscale` | Tailscale и Headscale, [инструкция](tailscale.md) |
| 6 | `ppp-mod-pptp` | PPTP |
| 7 | `luci-proto-sstp` | SSTP, сертификат сервера не проверяет |
| 8 | `kmod-tun` | виртуальный интерфейс для других программ |

### iPhone как модем

| № | Пакет | Для чего |
|---|---|---|
| 1 | `kmod-usb-net-ipheth`, `usbmuxd` | драйвер и подтверждение «Доверять», [инструкция](usb-modems.md#iphone) |
| 2 | `libimobiledevice-utils` | ручное сопряжение, если сети нет |

### DNS

| № | Пакет | Для чего |
|---|---|---|
| 1 | `luci-app-https-dns-proxy`, `luci-i18n-https-dns-proxy-ru` | DNS через HTTPS |
| 2 | `stubby` | DNS через TLS |
| 3 | `dnsmasq-full` | `dnsmasq` с поддержкой `nftset`, нужен для маршрутов по сайтам |

### Маршруты и скорость

| № | Пакет | Для чего |
|---|---|---|
| 1 | `luci-app-pbr`, `luci-i18n-pbr-ru` | маршруты по сайтам и адресам |
| 2 | `luci-app-wan-shaper`, `luci-i18n-wan-shaper-ru` | ограничение отдачи в коммутаторе, [инструкция](wan-shaper.md) |
| 3 | `luci-app-sqm`, `luci-i18n-sqm-ru` | SQM/QoS до 50 Мбит/с, аппаратный NAT выключить |

### IPTV

| № | Пакет | Для чего |
|---|---|---|
| 1 | `igmpproxy` | IPTV через multicast |
| 2 | `luci-app-udpxy`, `luci-i18n-udpxy-ru` | IPTV через HTTP |

### Остальное

| № | Пакет | Для чего |
|---|---|---|
| 1 | `luci-app-wired-8021x`, `luci-i18n-wired-8021x-ru` | 802.1X по кабелю, [инструкция](wired-8021x.md) |
| 2 | `luci-app-p910nd`, `luci-i18n-p910nd-ru` | USB-принтер |
| 3 | `kmod-usb-acm` | USB-устройства с последовательным портом (`ttyACM`) |
| 4 | `curl` | загрузка файлов |
| 5 | `ip-full` | полная версия команды `ip` |
