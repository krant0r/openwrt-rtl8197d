# Пакеты

[English](packages.en.md)

Версия 0.0.9, Smart Box One. Здесь основные пакеты, библиотеки и другие зависимости ставятся сами. Полный список того, что стоит в прошивке, с версиями: файл `packages.manifest` в [релизе](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).

- [Уже стоит в прошивке](#уже-стоит-в-прошивке)
- [Можно доустановить](#можно-доустановить)

## Уже стоит в прошивке

Ставить ничего не нужно.

### Веб-интерфейс

| Пакет | Для чего |
|---|---|
| `luci`, `luci-theme-bootstrap`, `luci-i18n-base-ru` | LuCI, русский язык |
| `luci-app-firewall`, `luci-i18n-firewall-ru` | страница firewall |
| `luci-app-package-manager`, `luci-i18n-package-manager-ru` | установка пакетов из LuCI |

### Сеть

| Пакет | Для чего |
|---|---|
| `kmod-rtl8196e-dsa` | порты коммутатора и аппаратный NAT |
| `firewall4`, `kmod-nft-offload`, `kmod-nft-tproxy` | firewall, ускорение NAT, основа для Podkop |
| `ppp`, `ppp-mod-pppoe`, `luci-proto-ppp` | PPPoE |
| `dnsmasq` | DNS и DHCP |
| `odhcp6c`, `odhcpd-ipv6only`, `luci-proto-ipv6` | IPv6 |
| `kmod-tcp-bbr` | TCP BBR |

### Wi-Fi

| Пакет | Для чего |
|---|---|
| `wpad-mesh-mbedtls` | точка, клиент, WPA2 и WPA3, mesh, 802.1X |
| `kmod-rtl8192ee`, `kmod-rtl8821ae` | драйверы 2,4 и 5 ГГц |
| `wireless-regdb`, `iw` | правила стран, диагностика |

### USB-модемы

| Пакет | Для чего |
|---|---|
| `usb-modeswitch` | переключает модем из режима флешки |
| `kmod-usb-net-cdc-ether`, `kmod-usb-net-rndis` | HiLink, RNDIS, Android |
| `kmod-usb-net-cdc-ncm`, `kmod-usb-net-huawei-cdc-ncm`, `comgt-ncm`, `luci-proto-ncm` | режим NCM |
| `kmod-usb-net-qmi-wwan`, `uqmi`, `luci-proto-qmi` | режим QMI |
| `kmod-usb-net-cdc-mbim`, `umbim`, `luci-proto-mbim` | режим MBIM |
| `kmod-usb-serial-option`, `comgt`, `luci-proto-3g` | режим PPP, старые 3G |

### USB-накопители

| Пакет | Для чего |
|---|---|
| `kmod-usb-storage`, `kmod-fs-ext4`, `kmod-fs-vfat`, `block-mount` | флешки и диски с ext4 и FAT32 |
| `usbutils` | команда `lsusb` |

### Остальное

| Пакет | Для чего |
|---|---|
| `unzip` | распаковка ZIP |
| `zram-swap` | сжатая память вместо файла подкачки |
| `apk-mbedtls` | менеджер пакетов |
| `dropbear`, `uclient-fetch` | SSH, загрузка файлов (`wget`) |

## Можно доустановить

В LuCI: «Система» → «Менеджер пакетов», обновить списки, найти пакет по имени, установить. Или по SSH:

```sh
apk update
apk add luci-proto-amneziawg
```

- **Нет интернета:** те же пакеты лежат в `…_packages.zip` своего релиза, команда есть в его [описании](https://github.com/krant0r/openwrt-rtl8197d/releases/latest).
- **После обновления прошивки** пакеты надо поставить заново. Настройки остаются.
- **Программы и модули с других сайтов**, даже для MIPS, на этом процессоре не работают: ему нужна своя сборка.
- Что проверено на роутере и какие есть ограничения: [таблица](../README.md#что-работает). Исходники: [ссылки](../README.md#пакеты-и-их-исходники).

### Обход DPI и прокси

| Пакет | Для чего |
|---|---|
| `luci-app-zapret2`, `luci-i18n-zapret2-ru` | zapret2: обход DPI без VPN, [инструкция](zapret2.md) |
| `podkop`, `luci-app-podkop`, `luci-i18n-podkop-ru` | Podkop: VLESS с REALITY по спискам |
| `wireproxy-awg` | прокси через AmneziaWG, медленный |

### VPN

| Пакет | Для чего |
|---|---|
| `luci-proto-amneziawg` | AmneziaWG |
| `luci-proto-wireguard` | WireGuard |
| `luci-app-openvpn`, `luci-i18n-openvpn-ru`, `openvpn-mbedtls` | OpenVPN |
| `xl2tpd` | L2TP |
| `ppp-mod-pptp` | PPTP |
| `luci-proto-sstp` | SSTP, сертификат сервера не проверяет |
| `kmod-tun` | виртуальный интерфейс для других программ |

### iPhone как модем

| Пакет | Для чего |
|---|---|
| `kmod-usb-net-ipheth`, `usbmuxd` | драйвер и подтверждение «Доверять», [инструкция](usb-modems.md#iphone) |
| `libimobiledevice-utils` | ручное сопряжение, если сети нет |

### DNS

| Пакет | Для чего |
|---|---|
| `luci-app-https-dns-proxy`, `luci-i18n-https-dns-proxy-ru` | DNS через HTTPS |
| `stubby` | DNS через TLS |
| `dnsmasq-full` | `dnsmasq` с поддержкой `nftset`, нужен для маршрутов по сайтам |

### Маршруты и скорость

| Пакет | Для чего |
|---|---|
| `luci-app-pbr`, `luci-i18n-pbr-ru` | маршруты по сайтам и адресам |
| `luci-app-wan-shaper`, `luci-i18n-wan-shaper-ru` | ограничение отдачи в коммутаторе, [инструкция](wan-shaper.md) |
| `luci-app-sqm`, `luci-i18n-sqm-ru` | SQM/QoS до 50 Мбит/с, аппаратный NAT выключить |

### IPTV

| Пакет | Для чего |
|---|---|
| `igmpproxy` | IPTV через multicast |
| `luci-app-udpxy`, `luci-i18n-udpxy-ru` | IPTV через HTTP |

### Остальное

| Пакет | Для чего |
|---|---|
| `luci-app-wired-8021x`, `luci-i18n-wired-8021x-ru` | 802.1X по кабелю, [инструкция](wired-8021x.md) |
| `luci-app-p910nd`, `luci-i18n-p910nd-ru` | USB-принтер |
| `kmod-usb-acm` | USB-устройства с последовательным портом (`ttyACM`) |
| `curl` | загрузка файлов |
| `ip-full` | полная версия команды `ip` |
