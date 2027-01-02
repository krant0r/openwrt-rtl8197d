# OpenWrt 25.12 для Realtek RTL8197D (Beeline Smart Box One и Smart Box N300)

[![Последний релиз](https://img.shields.io/github/v/release/krant0r/openwrt-rtl8197d?label=)](https://github.com/krant0r/openwrt-rtl8197d/releases/latest)

[English version](README.en.md)

В этом репозитории собраны исходники, патчи, собственные пакеты и скрипты порта OpenWrt 25.12 для роутеров на Realtek RTL8197D / RTL8197DL с процессором Lexra RLX5281.

<img src="docs/images/luci-status.ru.png" alt="Главная страница LuCI на Smart Box One" width="480">

## Оглавление

- [Поддерживаемые устройства](#поддерживаемые-устройства)
  - [Поиск радаров (DFS)](#поиск-радаров-dfs)
  - [Если роутер завис](#если-роутер-завис)
- [Что работает](#что-работает)
  - [Скорость VPN](#скорость-vpn)
- [Пакеты и их исходники](#пакеты-и-их-исходники)
- [Возможности](#возможности)
- [Структура репозитория](#структура-репозитория)
- [Сборка из исходников](#сборка-из-исходников)
  - [Сторонний пакет, инструкция для людей и LLM](docs/building-packages.md)
- [Загрузчики Smart Box One](#загрузчики-smart-box-one)
- [Прошивка](#прошивка)
  - [Smart Box One](#smart-box-one)
  - [Smart Box N300](#smart-box-n300)
  - [Откуда ставятся пакеты](#откуда-ставятся-пакеты)
- [GitHub Actions](#github-actions)
- [Использованные проекты](#использованные-проекты)
- [Лицензия](#лицензия)

## Поддерживаемые устройства

| № | Устройство | SoC | CPU | RAM / flash | Wi-Fi |
|---|---|---|---|---|---|
| 1 | Beeline Smart Box One | Realtek RTL8197DL | Lexra RLX5281, MIPS-I big-endian, soft-float | 64 MiB DDR2 / 16 MiB SPI-NOR | RTL8192ER 2.4 ГГц и RTL8812AR-VN 5 ГГц |
| 2 | Beeline Smart Box N300 | Realtek RTL8197D | Lexra RLX5281, MIPS-I big-endian, soft-float | 64 MiB DDR2 / 16 MiB SPI-NOR | RTL8192CE 2.4 ГГц |

**Wi-Fi 5 ГГц: только 802.11a/n, до 40 МГц.** Так устроен сам чип RTL8812AR-VN, в заводской прошивке то же самое. 802.11ac и 80 МГц он не умеет.

- В настройках выбирать `HT20` или `HT40`. Скорость соединения до 300 Мбит/с.
- `VHT80` не включать: точка видна, но пропадает при подключении первого клиента с 802.11ac.
- Каналы для точки доступа со страной RU, она стоит по умолчанию: 36–64, 132–140 и 149–165; каналы 140 и 165 только 20 МГц. Проверены каналы 36, 52, 132, 140, 149 и 165. Каналы 100–128 в России не разрешены.
- Если роутер не в России, выберите свою страну в настройках Wi-Fi для обоих радио: список каналов изменится.
- Телефоны и ноутбуки с 802.11ac и ax подключаются в режиме 802.11n.

**Мощность для RU не снижается.** Страна задаёт только список каналов. Чипы передают с мощностью из заводской калибровки при любой стране. В dBm драйвер её не знает, поэтому в веб-интерфейсе нет ни числа, ни настройки мощности. По российским правилам разрешено до 100 мВт на 2,4 ГГц и 5150–5350 МГц и до 200 мВт на 5650–5850 МГц.

У RLX5281 нет инструкций невыровненного доступа `lwl`, `lwr`, `swl` и `swr`, а также нет `rdhwr`. Тулчейн и эмуляция в ядре учитывают это ограничение.

Базовый коммит OpenWrt: `c1ce215cbc36b0ce9ba2c4f73a7860f83d441406` (OpenWrt 25.12.7). Ядро: Linux 6.18.71. Готовые образы и пакеты: [релизы](https://github.com/krant0r/openwrt-rtl8197d/releases).

### Поиск радаров (DFS)

Часть каналов 5 ГГц, 52–64 и 100–144, занимают ещё и метеорологические и военные радары. Чтобы Wi-Fi им не мешал, во многих странах роутер обязан сначала послушать такой канал не меньше минуты, а услышав радар, уйти на другой. Эта функция называется DFS. Людей и движение в комнате она не ищет, скорость и дальность не увеличивает.

**В нашем драйвере DFS нет.** Что это значит:

- Проще всего выбрать канал 36–48 или 149–165, если он разрешён в вашей стране: там поиск радаров не нужен.
- Со страной RU каналы 52–64 и 132–140 работают, но радар роутер не заметит и канал не сменит. Рядом с аэропортом или метеостанцией их лучше не брать.
- В странах, где DFS обязателен, например почти во всей Европе, такие каналы в списке не появятся.

### Если роутер завис

В прошивке всегда работает аппаратный сторожевой таймер. Он сам перезагружает роутер:

- ядро упало с ошибкой: через несколько секунд;
- роутер завис намертво и не отвечает даже на ping: примерно через 11 минут, питание можно не трогать.

Если зависла только одна программа, таймер не сработает.

## Что работает

Состояние [последнего релиза](https://github.com/krant0r/openwrt-rtl8197d/releases/latest) на Smart Box One с загрузчиком D-Link. N300 здесь не проверялся.

✅ проверено на роутере, 🧪 собрано, но проверено не полностью, 🚫 не планируется, ❌ невозможно.

⚡ работу делает отдельный блок чипа, процессор почти свободен. Без этого знака всё считает процессор.

| № | | Функция | Подробности | Ограничения |
|---|---|---|---|---|
|  |  | **Интернет и сеть** |  |  |
| 1 | ✅ | ⚡ WAN по кабелю, DHCP | 95 Мбит/с в обе стороны |  |
| 2 | ✅ | ⚡ PPPoE | 94 Мбит/с в обе стороны, с ускорением |  |
| 3 | ✅ | ⚡ Аппаратный NAT | включён по умолчанию | только IPv4 и только между проводными портами; пропускает мимо firewall примерно 1 из 1000 чужих пакетов на порт, занятый ускоренным соединением |
| 4 | ✅ | Интернет по Wi-Fi (WISP) | клиент 2,4 ГГц, после обрыва возвращается сам | аппаратный NAT на Wi-Fi не действует |
| 5 | ✅ | Резервный интернет | основной кабель, запасной Wi-Fi, переключение за 1–6 с |  |
| 6 | ✅ | ⚡ Ретранслятор по кабелю | роутер без NAT раздаёт сеть главного роутера, 94 и 97 Мбит/с | настраивается вручную: порт WAN в `br-lan`, свой DHCP выключить |
| 7 | ✅ | 802.1X по кабелю (`wired-8021x`) | пакет со страницей в LuCI; роутер входит в сеть провайдера или офиса через WAN, а порт LAN открывается только после входа через RADIUS; без входа и с неверным паролем порт закрыт, после входа 11,9 МБ/с; [инструкция](docs/wired-8021x.md) | нужен свой RADIUS-сервер; первое устройство открывает порт всем, кто за ним; порт, через который настраиваешь роутер, не защищать; на роутере проверен PEAP, остальные способы только в контейнерах; мосты с фильтрацией VLAN не поддерживаются |
| 8 | ✅ | Firewall | снаружи закрыты все порты: IPv4 и все 65535 портов TCP по IPv6 | см. аппаратный NAT; на ping по IPv6 домашние устройства снаружи отвечают |
| 9 | ✅ | IPv6 | DHCPv6 с выдачей сети клиентам, 87 Мбит/с в обе стороны, процессор 54–70% | работает программно: в чипе нет таблиц IPv6 |
| 10 | ✅ | ⚡ Гостевая сеть, WAN через VLAN | WAN в VLAN 20 с аппаратным NAT: 94 Мбит/с в обе стороны, процессор 13%, свой MAC у VLAN тоже работает; гостевой VLAN: из 3956 чужих пакетов в домашнюю сеть не прошёл ни один | гости идут мимо аппаратного NAT |
| 11 | ✅ | IPTV: `igmpproxy`, `udpxy` | пакеты; тестовый поток 10 Мбит/с дошёл без потерь, процессор 33% | сразу после запуска `igmpproxy` первый канал теряет одну секунду; для `udpxy` надо разрешить входящий UDP на 224.0.0.0/4 в firewall; с настоящим IPTV не проверено |
| 12 | ✅ | SQM/QoS | пакеты, очередь CAKE | предел около 50 Мбит/с, дальше не хватает процессора; аппаратный NAT надо выключить, поток идёт мимо очереди |
| 13 | ✅ | ⚡ Ограничение отдачи в коммутаторе (`wan-shaper`) | пакет со страницей в LuCI; вместе с аппаратным NAT: при лимите 20 Мбит/с выходит 19,7, ping под нагрузкой 8–9 мс вместо 8–91, процессор до 19%; [инструкция](docs/wan-shaper.md) | только отдача, загрузку не ограничивает; одна очередь на весь порт, между устройствами скорость не делит; при 5 Мбит/с ping 25–35 мс; вместе с SQM на одном порту не работает |
| 14 | ✅ | DNS через HTTPS (`https-dns-proxy`) и TLS (`stubby`) | пакеты | `stubby` после установки надо указать в настройках DNS; для TLS нужно около 2 МБ (OpenSSL); `https-dns-proxy` меняет настройки DNS и может мешать Podkop |
| 15 | ✅ | Маршрут по сайтам и адресам (`pbr`, `dnsmasq-full`) | пакеты, проверены маршрут по адресу и по имени сайта: один сайт по кабелю, остальное по Wi-Fi | если интернет идёт по Wi-Fi, в настройках `pbr` вместо `wan` надо указать его интерфейс, например `wwan`; `dnsmasq-full` сам заменяет `dnsmasq`, проверки DNSSEC в нём нет |
| 16 | ✅ | Проброс портов socat | в образе; на роутере проверены установка и проброс с `fork`, два соединения подряд; служба выключена, пример настройки в `/etc/config/socat`; проброс туда, куда не достаёт firewall: на другой порт самого роутера, TCP↔UDP, в UNIX-сокет | без SSL: socat умеет TLS только с OpenSSL (1,8 МБ), mbedTLS из прошивки он не поддерживает; классический WAN→LAN быстрее и правильнее делать правилом firewall |
|  |  | **Wi-Fi** |  |  |
| 17 | ✅ | Точка 5 ГГц | 802.11a/n, HT40, 300 Мбит/с, из интернета до 7,7 МБ/с, WPA2 и WPA3 | проверены каналы 36, 52, 132, 140, 149, 165; скорость ограничивает процессор |
| 18 | ❌ | 802.11ac, 80 МГц |  | чип не умеет |
| 19 | ✅ | Точка 2,4 ГГц | HT20 и HT40, WPA2 и WPA3 | с WPA3 подключаются не все ноутбуки, лучше WPA2; своя сеть только одна |
| 20 | ✅ | Повторитель на 2,4 ГГц | клиент и точка одновременно | канал задаёт чужая сеть; пока она недоступна, своя точка на 2,4 ГГц выключена |
| 21 | ✅ | Повторитель на 5 ГГц | клиент и точка одновременно, через телефон до 6,2 МБ/с | канал задаёт чужая сеть; пока она недоступна, своя точка на 5 ГГц выключена |
| 22 | ✅ | Mesh (802.11s) на 2,4 или 5 ГГц вместе с точками на обоих диапазонах | WPA3 (SAE); mesh и точка работают на одном радио, всё в одной локальной сети; соседом был компьютер с картой Atheros. Из mesh в кабель: 2,4 ГГц 9,4 МБ/с, 5 ГГц 5,8 МБ/с (сосед умел только 20 МГц). Под нагрузкой на mesh и точку сразу потерь нет, в сумме 9,6 и 10,0 МБ/с | канал задать числом, с `auto` mesh не запускается; mesh и подключение к чужому Wi-Fi на одном радио вместе не работают; одна точка и один mesh на радио; скорость делится между mesh и точкой; больше одного соседа не проверено |
| 23 | ✅ | Вход в Wi-Fi по логину (802.1X, WPA2 и WPA3-Enterprise) | с сервером FreeRADIUS, способы PEAP и TTLS; неверный пароль отклоняется | нужен свой RADIUS-сервер; проверено на 2,4 ГГц; 192-битного режима нет |
| 24 | ✅ | ⚡ Шифрование Wi-Fi | AES (CCMP) для WPA2 и WPA3 считает чип Wi-Fi | шифры GCMP и CCMP-256 считает процессор |
| 25 | ✅ | Восстановление после сбоя Wi-Fi | `wifi-recover` перезапускает радио, роутер только в крайнем случае |  |
| 26 | 🧪 | Повтор калибровки Wi-Fi при нагреве | 2,4 и 5 ГГц; на 2,4 ГГц проверен под нагрузкой | на 5 ГГц проверен только с пониженным порогом; прирост скорости не измерен |
| 27 | 🧪 | Спящие телефоны | кадры «для всех» ждут пробуждения | с настоящим спящим телефоном не проверено |
| 28 | 🚫 | Поиск радаров (DFS) | нужен, чтобы Wi-Fi не мешал метеорологическим и военным радарам на каналах 52–64 и 100–144; [подробнее](#поиск-радаров-dfs) | в драйвере его нет, его можно доработать, но пользы мало: каналы 36–48 и 149–165 работают без поиска радаров |
|  |  | **VPN** |  |  |
| 29 | ✅ | AmneziaWG | пакет со страницей в LuCI: ключ из файла `.vpn` или `.conf`, через туннель весь интернет или только выбранные сети, вход на роутер из VPN; приём 1,9–2,0 МБ/с, отдача 1,9–2,0 МБ/с, процессор 93–100% | скорость ограничивает процессор; через Wi-Fi 2,4 ГГц и далёкий сервер 9–10 Мбит/с |
| 30 | ✅ | Podkop | пакеты; VLESS с REALITY и Vision: приём 1,5, отдача 1,3–1,5 МБ/с, процессор 50–85% | только TCP; при запуске DNS не отвечает несколько секунд |
| 31 | ✅ | [zapret2](https://github.com/bol-van/zapret2) | пакет со страницей в LuCI; оригинал автора, версия 1.0.9; подбор стратегии прямо на странице; [инструкция](docs/zapret2.md). У настоящего провайдера ноутбук за роутером открыл YouTube, Instagram и X, без zapret2 они не открывались. Аппаратный NAT остаётся включён: 94 Мбит/с, процессор до 12% | по умолчанию выключен, стратегию надо подбирать под провайдера; из найденных подбором часть работает не со всеми сайтами и браузерами; новых соединений HTTPS около 40 в секунду вместо 300 с лишним; только IPv4; видео и QUIC не проверены |
| 32 | ✅ | `wireproxy-awg` | пакет, прокси SOCKS5 и HTTP через AmneziaWG; 0,09 МБ/с, процессор 100% | очень медленно и занимает 5 МБ, лучше AmneziaWG |
| 33 | ✅ | Tailscale | пакет; вход через свой сервер Headscale, прямое соединение, выходной узел для самого роутера, доступ к роутеру и LuCI из сети Tailscale; приём 0,17, отдача 0,27 МБ/с, процессор 70–85%; [инструкция](docs/tailscale.md) | медленный, лучше WireGuard; страницы в LuCI нет; нужно 5 МБ флеша и около 20 МБ памяти; выходной узел для домашних устройств не проверен |
| 34 | ✅ | tailsocks | пакет, прокси SOCKS5 и HTTP через выходной узел Tailscale; приём 0,04–0,12, отдача 0,02 МБ/с, процессор 100%; [инструкция](docs/tailscale.md#tailsocks) | очень медленный: страница открывается 2–17 с, первый запрос иногда не проходит; нужно 6 МБ флеша; вместе с Tailscale не поместится |
| 35 | ✅ | WireGuard | пакет; приём 2,8–3,0, отдача 2,4–2,8 МБ/с, процессор 98% | после установки пакета нужна перезагрузка |
| 36 | ✅ | L2TP | пакет; приём 4,0, отдача 5,5 МБ/с, процессор 97% | проверен без шифрования, IPsec не проверялся; после установки нужна перезагрузка |
| 37 | ✅ | PPTP | пакет; приём 2,5, отдача 2,9 МБ/с, процессор 98% | шифрование (MPPE) давно взломано |
| 38 | ✅ | OpenVPN | пакет; ChaCha20: приём 0,96, отдача 0,94 МБ/с, процессор 97%; AES-128: 0,52 и 0,60 МБ/с, 98% | всё шифрует процессор, ускорения в ядре (DCO) нет; проверен из командной строки, не через LuCI |
| 39 | ✅ | SSTP | пакет; приём 0,36, отдача 0,42 МБ/с, процессор 98% | **сертификат сервера не проверяется**, подделку сервера клиент не заметит; нужно около 2 МБ (OpenSSL); LuCI не показывает адрес, хотя туннель работает; после установки нужна перезагрузка |
|  |  | Как измерены эти пять VPN | по очереди, включён только один, интернет по кабелю; без VPN там же: 11,9 и 12,1 МБ/с, процессор 8% | через интернет по Wi-Fi 2,4 ГГц примерно вдвое медленнее |
|  |  | **USB** |  |  |
| 40 | ✅ | USB-накопитель | ext4, чтение 18 МБ/с, запись 13 МБ/с |  |
| 41 | ✅ | USB-модемы | ZTE MF823 (Qualcomm MDM9215) работает; [список модемов и чипов](docs/usb-modems.md). Драйверы в прошивке, для модемов с DHCP готов интерфейс `modem` | остальные модели из списка и готовый интерфейс с настоящим модемом не проверены; для iPhone нужны [два пакета](docs/usb-modems.md#iphone) |
| 42 | 🧪 | iPhone как модем | пакеты; шифрование mbedTLS, которое уже есть в прошивке, OpenSSL не нужен: 0,3 МБ флеша и 2 МБ памяти; [инструкция](docs/usb-modems.md#iphone) | программы и драйвер на роутере запускаются, с настоящим iPhone не проверено |
| 43 | 🧪 | Страница модема: сигнал, SMS, диапазоны | отдельный пакет автора [fildunsky/luci-app-5gmodem](https://github.com/fildunsky/luci-app-5gmodem), версия lite ставится и работает вместе с нашими драйверами; [инструкция](docs/usb-modems.md#страница-модема-в-luci) | **даже без модема занимает 20% процессора**; нужно 3 МБ флеша и 6 МБ памяти; с настоящим модемом не проверена |
| 44 | 🧪 | USB-принтер (`p910nd`) | пакет со страницей в LuCI | с настоящим принтером не проверен |
| 45 | ✅ | Пакеты на USB-накопителе (extroot) | без флешки роутер тоже загружается; [инструкция](docs/smartbox-one.md#пакеты-и-настройки-на-флешке) | на флешке лежат пароли роутера; `sysupgrade` с флешкой не проверен |
|  |  | **Система** |  |  |
| 46 | ✅ | Веб-интерфейс LuCI | русский и английский |  |
| 47 | ✅ | Обновление через `sysupgrade` | настройки сохраняются |  |
| 48 | ✅ | Пакеты через `apk` | свой подписанный репозиторий для каждой сборки | свободно около 7 МБ, все пакеты сразу не поместятся, для этого нужна флешка |
| 49 | ✅ | `unzip` | в прошивке; архив скачан и распакован на роутере | в списке файлов (`unzip -l`) русские имена показаны знаками `?`, распаковываются они верно |
| 50 | ✅ | Точное время (NTP) | ошибка около 0,01 с | своих часов нет: после включения время неверное, пока нет интернета |
| 51 | ✅ | MAC и калибровка Wi-Fi | свои значения из флеша |  |
| 52 | ✅ | Сброс настроек кнопкой | держать 10 с; роутер сам перезагружается, через 1,5 мин снова доступен; MAC и калибровка Wi-Fi сохраняются | короткое нажатие только перезагружает роутер |
| 53 | ✅ | ⚡ Сторожевой таймер | сам перезагружает зависший роутер, после падения ядра через несколько секунд | если роутер завис намертво, ждать около 11 минут; причина падения не сохраняется |
| 54 | ❌ | Аппаратное шифрование для VPN и TLS | AES считает процессор; [как проверялось](docs/building-packages.md#проверить-аппаратный-блок) | блока шифрования в чипе нет, он есть в других чипах Realtek |
| 55 | 🧪 | Образы для загрузчика Sercomm |  | проверены только на ПК |
| 56 | ✅ | Образы для загрузчика MouseBOOT v4 | [установка](docs/smartbox-one.md#загрузчик-mouseboot-v4) | установка через страницу загрузчика проверена на роутере, обновление из OpenWrt только в эмуляторе платы |
| 57 | 🧪 | Образы для загрузчика MouseBOOT v5 | [установка](docs/smartbox-one.md#загрузчик-mouseboot-v5) | на роутере не проверены. Формат проверен кодом автора, запуск в эмуляторе платы. Под настройки и пакеты остаётся около 6 МБ |

### Скорость VPN

В Мбит/с, от быстрых к медленным. Скорость ограничивает процессор. Без VPN роутер даёт 95 Мбит/с.

| № | VPN | Приём | Отдача | Особенности |
|---|---|---|---|---|
| 1 | L2TP | 32 | 44 | без шифрования |
| 2 | WireGuard | 22–24 | 19–22 | самый быстрый с надёжным шифрованием |
| 3 | PPTP | 20 | 23 | шифрование давно взломано |
| 4 | AmneziaWG | 15–16 | 15–16 | обход блокировок, всё устройство целиком |
| 5 | Podkop (VLESS, REALITY) | 12 | 10–12 | обход блокировок, только TCP |
| 6 | OpenVPN, ChaCha20 | 7,7 | 7,5 |  |
| 7 | OpenVPN, AES-128 | 4,2 | 4,8 |  |
| 8 | SSTP | 2,9 | 3,4 | сертификат сервера не проверяется |
| 9 | Tailscale | 1,3 | 2,1 | не нужен внешний адрес; подходит для входа на роутер издалека |
| 10 | `wireproxy-awg` | 0,7 | не измерена | прокси |
| 11 | tailsocks | 0,3–0,9 | 0,2 | прокси |

L2TP, WireGuard, PPTP, AmneziaWG, OpenVPN и SSTP измерены по кабелю в одинаковых условиях. Остальные измерены отдельно, Tailscale и tailsocks при интернете по Wi-Fi 2,4 ГГц, поэтому их сравнение примерное.

## Пакеты и их исходники

**[Что уже стоит в прошивке и что можно доустановить](docs/packages.md)**: отдельные списки. Здесь ссылки на исходники главного из того, что собирается вместе с прошивкой. «Пакет» значит, что его надо поставить через `apk` или LuCI. Точные версии: [список сборки](configs/github-build.packages) и [фиды OpenWrt](configs/feeds.buildinfo).

| № | Пакет | Для чего | Где | Исходники |
|---|---|---|---|---|
| 1 | `luci` | веб-интерфейс | в прошивке | [github.com/openwrt/luci](https://github.com/openwrt/luci) |
| 2 | `wpad` (hostapd, wpa_supplicant) | Wi-Fi и 802.1X | в прошивке | [w1.fi/cgit/hostap](https://w1.fi/cgit/hostap/) |
| 3 | `dnsmasq`, `dnsmasq-full` | DNS и DHCP | `dnsmasq` в прошивке, `dnsmasq-full` пакет | [thekelleys.org.uk/dnsmasq](https://thekelleys.org.uk/dnsmasq/) |
| 4 | `firewall4` | firewall | в прошивке | [github.com/openwrt/firewall4](https://github.com/openwrt/firewall4) |
| 5 | `ppp` | PPPoE, PPTP, L2TP | в прошивке | [github.com/ppp-project/ppp](https://github.com/ppp-project/ppp) |
| 6 | `unzip` | распаковка ZIP | в прошивке | [infozip.sourceforge.net/UnZip.html](https://infozip.sourceforge.net/UnZip.html) |
| 7 | `zapret2` | обход DPI | пакет | [github.com/bol-van/zapret2](https://github.com/bol-van/zapret2) |
| 8 | `podkop` | маршрут по спискам через прокси | пакет | [github.com/itdoginfo/podkop](https://github.com/itdoginfo/podkop) |
| 9 | `kmod-amneziawg` | модуль ядра AmneziaWG | пакет | [github.com/amnezia-vpn/amneziawg-linux-kernel-module](https://github.com/amnezia-vpn/amneziawg-linux-kernel-module) |
| 10 | `amneziawg-tools` | настройка AmneziaWG | пакет | [github.com/amnezia-vpn/amneziawg-tools](https://github.com/amnezia-vpn/amneziawg-tools) |
| 11 | `luci-proto-amneziawg` | протокол AmneziaWG в LuCI | пакет | [github.com/karen07/amneziawg-openwrt-package](https://github.com/karen07/amneziawg-openwrt-package) |
| 12 | `wireproxy-awg` | прокси через AmneziaWG | пакет | [github.com/artem-russkikh/wireproxy-awg](https://github.com/artem-russkikh/wireproxy-awg) |
| 13 | `tailscale` | Tailscale и Headscale | пакет | [github.com/tailscale/tailscale](https://github.com/tailscale/tailscale) |
| 14 | `tailsocks` | прокси через Tailscale | пакет | [github.com/ItalyPaleAle/tailsocks](https://github.com/ItalyPaleAle/tailsocks) |
| 15 | `wireguard-tools` | WireGuard | пакет | [github.com/WireGuard/wireguard-tools](https://github.com/WireGuard/wireguard-tools) |
| 16 | `openvpn-mbedtls` | OpenVPN | пакет | [github.com/OpenVPN/openvpn](https://github.com/OpenVPN/openvpn) |
| 17 | `xl2tpd` | L2TP | пакет | [github.com/xelerance/xl2tpd](https://github.com/xelerance/xl2tpd) |
| 18 | `sstp-client` | SSTP | пакет | [gitlab.com/sstp-project/sstp-client](https://gitlab.com/sstp-project/sstp-client) |
| 19 | `https-dns-proxy` | DNS через HTTPS | пакет | [github.com/aarond10/https_dns_proxy](https://github.com/aarond10/https_dns_proxy) |
| 20 | `stubby`, `getdns` | DNS через TLS | пакет | [github.com/getdnsapi/stubby](https://github.com/getdnsapi/stubby) |
| 21 | `pbr` | маршрут по сайтам и адресам | пакет | [github.com/mossdef-org/pbr](https://github.com/mossdef-org/pbr) |
| 22 | `igmpproxy` | IPTV | пакет | [github.com/pali/igmpproxy](https://github.com/pali/igmpproxy) |
| 23 | `udpxy` | IPTV | пакет | [github.com/pcherenkov/udpxy](https://github.com/pcherenkov/udpxy) |
| 24 | `sqm-scripts` | SQM/QoS | пакет | [github.com/tohojo/sqm-scripts](https://github.com/tohojo/sqm-scripts) |
| 25 | `usb-modeswitch` | USB-модемы | в прошивке | [www.draisberghof.de/usb_modeswitch](https://www.draisberghof.de/usb_modeswitch/) |
| 26 | `uqmi` | USB-модемы | в прошивке | [github.com/openwrt/uqmi](https://github.com/openwrt/uqmi) |
| 27 | `umbim` | USB-модемы в режиме MBIM | в прошивке | [github.com/openwrt/umbim](https://github.com/openwrt/umbim) |
| 28 | `comgt-ncm` | USB-модемы в режиме NCM | в прошивке | [github.com/openwrt/openwrt](https://github.com/openwrt/openwrt/tree/main/package/network/utils/comgt) |
| 29 | `usbmuxd` | iPhone как USB-модем | пакет | [github.com/libimobiledevice/usbmuxd](https://github.com/libimobiledevice/usbmuxd) |
| 30 | `libimobiledevice-utils` | сопряжение с iPhone | пакет | [github.com/libimobiledevice/libimobiledevice](https://github.com/libimobiledevice/libimobiledevice) |
| 31 | `p910nd` | USB-принтер | пакет | [sourceforge.net/projects/p910nd](https://sourceforge.net/projects/p910nd/) |
| 32 | `curl` | загрузка файлов, нужен zapret2 | пакет | [github.com/curl/curl](https://github.com/curl/curl) |
| 33 | `wan-shaper`, `wired-8021x` | ограничение отдачи, 802.1X по кабелю | пакет | этот репозиторий: [wan-shaper](package/wan-shaper), [wired-8021x](package/network/services/wired-8021x) |

## Возможности

- OpenWrt 25.12.7 и Linux 6.18.71.
- Нативный Lexra-тулчейн: binutils 2.45.1, GCC 15.2.0 и musl, а также патчи Go и Rust для RLX5281. Собранный код проверяется на отсутствие `lwl`/`lwr`/`swl`/`swr`.
- 5-портовый DSA-драйвер (`kmod-rtl8196e-dsa`) для `lan1`–`lan4` и `wan`: аппаратные VLAN, FDB, счётчики MIB, mirroring, IGMP MDB, Pause и EEE, ingress policer, storm control и `BMCR_PDOWN`, чтобы `ip link set <port> down` физически выключал PHY.
- `kmod-rtl8196e-dsa` встроен в образы и загружается автоматически. Тот же модуль опубликован отдельным `.apk`.
- Аппаратный NAT ASIC. Измеренная скорость 94–95 Мбит/с в обе стороны, процессор занят на 3–10%.
- Mainline `mac80211` / `rtlwifi`, включая исправления RTL8192EE для big-endian MIPS и режима AP.
- Дополнительный `podkop-vlessd`: VLESS-клиент на C11 и LuCI-приложение из пакетов podkop. В образ по умолчанию он не входит. Ограничения этого клиента:
  - Только TCP поверх TLS или REALITY. UDP к адресам из списков отклоняется, а не идёт через прокси.
  - Сертификаты не проверяются. Без REALITY в ссылке нужен `allowInsecure=1`, и тогда любой на пути может выдать себя за сервер. Лучше использовать REALITY.
  - Вышестоящий DNS только по обычному UDP (`dns_type` `udp`), без DoH и DoT.
  - Одна секция proxy. Секции exclusion и block, `routing_excluded_ips`, WebSocket и gRPC отклоняются с сообщением в журнале. `urltest` использует первый сервер.
  - Криптография собственная. Она проходит открытые тестовые векторы, но независимого аудита не было, и защиты от атак по времени через кэш нет.
- Образы Smart Box One для загрузчиков Sercomm, D-Link DIR-815/AC, MouseBOOT v4 и v5, образы Realtek `cs6c` для N300. Для обоих устройств есть `sysupgrade`.

## Структура репозитория

```
README.md, README.en.md   документация на русском и английском
LICENSE                   GPL-2.0-only
scripts/
  setup-openwrt.sh        клонирование закреплённого коммита OpenWrt, наложение исходников, патчи и установка фидов
  prepare-toolchain.sh    сборка Lexra-тулчейна
  build.sh                сборка таргета, kmod-rtl8196e-dsa, sysupgrade и factory-образов
  check-imem.py           все функции из списка I-MEM попали в I-MEM собранного ядра
  check-lexra.sh          проверка собранных ELF на lwl/lwr/swl/swr
  check-images.py         проверка готовых образов
  collect-images.sh       файлы Smart Box One с понятными именами, по загрузчикам
  publish-feed.sh         репозиторий пакетов на GitHub Pages
  smartbox-flash.py       MAC, калибровка и полный образ флеша на своём ПК
  make-factory-images.sh  повторная сборка образов из уже скомпилированного дерева
  number-tables.py        номера строк в таблицах документации
docker/
  Dockerfile              окружение сборки
  build-package.sh        сборка отдельных пакетов
  hwprobe/                пример проверки аппаратного блока
target/linux/rtl8197d/    таргет, DTS, файлы ядра, сборщики образов
target/linux/generic/     generic-патчи, hack, pending и config для Linux 6.18
package/                  kmod-rtl8196e-dsa, zapret2, wan-shaper, wired-8021x, wireproxy-awg, tailsocks, podkop, патчи ядра и Wi-Fi
toolchain/                Lexra-патчи binutils, GCC 15 и musl
feeds-overlay/packages/   Lexra-патчи Go, Rust и нескольких пакетов
patches/                  отличия от закреплённого коммита OpenWrt и коммитов фидов
configs/                  закреплённые коммиты, feeds и конфигурации сборки
docs/                     инструкции, списки пакетов, описание DSA с матрицей тестов
.github/workflows/build.yml  проверки, образы Smart Box One и пакеты
public-key.pem            открытый ключ репозитория пакетов
```

`patches/openwrt/0001-openwrt-rtl8197d-base.part*.patch` — diff отслеживаемых файлов OpenWrt относительно `c1ce215c`. В нём обновления упаковки ядра под Linux 6.18 и удаление старых generic-патчей 6.12.

## Сборка из исходников

**Нужен только один пакет?** [Как собрать сторонний пакет](docs/building-packages.md): Dockerfile, готовые команды, проверка в эмуляторе и на роутере, проверка аппаратных блоков. Страница написана и для LLM-агентов: достаточно дать агенту ссылку на неё. Ниже сборка всей прошивки.

Нужны обычные зависимости сборки OpenWrt: `build-essential`, `clang`, `flex`, `bison`, `gawk`, `gettext`, `git`, `libncurses-dev`, `libssl-dev`, `python3`, `rsync`, `unzip`, `wget`, `zlib1g-dev`, `file`, `swig`, `time`.

```sh
git clone https://github.com/krant0r/openwrt-rtl8197d.git
cd openwrt-rtl8197d
scripts/setup-openwrt.sh
scripts/prepare-toolchain.sh
scripts/build.sh
```

`scripts/setup-openwrt.sh` клонирует OpenWrt на коммит из `configs/openwrt-commit.txt`, применяет `patches/openwrt/0001-openwrt-rtl8197d-base.part*.patch`, копирует `target/`, `package/` и `toolchain/`, переключает фиды на коммиты из `configs/feeds.buildinfo`, применяет патчи фидов и копирует `feeds-overlay/`.

`PROFILE` для `scripts/build.sh`:

- `images` (по умолчанию): конфигурация опубликованных образов Smart Box.
- `smartbox-one` или `smartbox-n300`: та же конфигурация. Оба устройства выбраны вместе.
- `all`: конфигурация полной сборки пакетов.

Образы появляются в `openwrt/bin/targets/rtl8197d/generic/`.

Форматы factory собирает `target/linux/rtl8197d/image/Makefile` вместе с `mkcs6c.py`, `mksercomm.py`, `mkbeeline.py` и `mkdir815ac.py`. `scripts/make-factory-images.sh` повторяет этот шаг.

После сборки `scripts/check-lexra.sh` дизассемблирует модули ядра и разделяемые библиотеки и завершается с ошибкой, если найдены `lwl`, `lwr`, `swl` или `swr`.

## Загрузчики Smart Box One

OpenWrt работает с тремя загрузчиками. Менять загрузчик для неё не нужно, но у каждого свои файлы: **образ для другого загрузчика не запустится**. [Как узнать, какой стоит](docs/smartbox-one.md#какой-загрузчик-стоит).

| № | | Sercomm | D-Link DIR-815/AC | MouseBOOT v4 |
|---|---|---|---|---|
| 1 | Где встречается | заводской, с прошивкой Билайна | с прошивкой D-Link | с неофициальным портом Keenetic |
| 2 | Образы OpenWrt проверены | 🧪 только на ПК | ✅ на роутере | ✅ установка на роутере, обновление в эмуляторе |
| 3 | Сам загрузчик | 128 КБ, внутри MAC и калибровка | 64 КБ | 64 КБ |
| 4 | Отдельная заводская recovery | **3584 КБ (3,5 МБ)** | нет, страница восстановления в самом загрузчике | нет, страница восстановления в самом загрузчике |
| 5 | MAC, настройки, резерв | 640 КБ | 128 КБ | 256 КБ |
| 6 | **Всего занято из 16 МБ** | **4352 КБ (4,25 МБ)** | **192 КБ (0,2 МБ)** | **320 КБ (0,3 МБ)** |
| 7 | **Остаётся для OpenWrt** | **11,75 МБ** | **15,8 МБ** | **15,7 МБ** |
| 8 | Из них занимает прошивка | 7,9 МБ | 7,9 МБ | 7,9 МБ |
| 9 | **Свободно под пакеты и настройки**, расчёт | **около 3,9 МБ** | **около 7,9 МБ** | **около 7,8 МБ** |
| 10 | Восстановление в браузере | страницы по кнопке нет; при повреждённой прошивке сам запускает заводскую recovery на `192.168.1.1` | `192.168.0.1`, держать Reset 25 секунд при включении | `192.168.1.1`, держать Reset при включении |
| 11 | Копия флеша из браузера | нет | нет | есть, по разделам |
| 12 | Что проверяет при запуске | ядро и файлы | ядро | только заголовок |
| 13 | Повреждение после загрузки | загрузчик уже проверил | `fwcheck` проверяет ядро и файлы, пишет в журнал | `fwcheck` проверяет ядро и файлы, пишет в журнал |
| 14 | MAC и калибровка Wi-Fi | берутся сами | записать самому в раздел `MAC` | раздел `MAC`, как с D-Link |
| 15 | Первая установка | `…_sercomm_beeline-web.img` | `…_dlink_emergency.bin`, из веб-интерфейса D-Link `…_dlink_sysupgrade.bin` | `…_mouseboot-v4_sysupgrade.bin` |
| 16 | Обновление из OpenWrt | `…_sercomm_sysupgrade.bin` | `…_dlink_sysupgrade.bin` | `…_mouseboot-v4_sysupgrade.bin` |
| 17 | Инструкция | [установка](docs/smartbox-one.md#заводской-загрузчик-sercomm) | [установка](docs/smartbox-one.md#загрузчик-d-link-аварийная-страница) | [установка](docs/smartbox-one.md#загрузчик-mouseboot-v4) |

У Sercomm для OpenWrt меньше места не из-за самого загрузчика, а из-за отдельной recovery: это вторая маленькая прошивка, загрузчик запускает её, когда основная повреждена. Занимать её место нельзя. Файловая система берёт часть свободного места себе, около 0,4 МБ.

[Обновление](docs/smartbox-one.md#обновить-openwrt) одинаковое для всех. Поведение Sercomm и MouseBOOT при сбоях проверено только в эмуляторе. У MouseBOOT v5 другая разметка флеша и [свой файл](docs/smartbox-one.md#загрузчик-mouseboot-v5), на роутере он не проверен. Самих загрузчиков в релизах нет.

## Прошивка

### Smart Box One

Файлы лежат в [релизах](https://github.com/krant0r/openwrt-rtl8197d/releases/latest), порядок действий в [инструкции](docs/smartbox-one.md): прошивка, восстановление, MAC и калибровка. Какой файл нужен для вашего загрузчика, видно в [таблице выше](#загрузчики-smart-box-one).

Обновить из OpenWrt: «Система» → «Восстановление/Обновление», файл `…_sysupgrade.bin` для своего загрузчика. Настройки сохраняются.

### Smart Box N300

Этот форк образы N300 не выпускает. Их можно [собрать](#сборка-из-исходников) или взять у исходного проекта, исправлений этого форка там нет:

- [sysupgrade](https://cloud.remo-tex.ru/openwrt/25.12-rtl8197d/targets/rtl8197d/generic/openwrt-25.12-snapshot-r0-b5d9aadb-rtl8197d-generic-beeline_smartbox-n300-squashfs-sysupgrade.bin), обновление из OpenWrt
- [factory, cs6c](https://cloud.remo-tex.ru/openwrt/25.12-rtl8197d/targets/rtl8197d/generic/openwrt-25.12-snapshot-r0-b5d9aadb-rtl8197d-generic-beeline_smartbox-n300-squashfs-factory-cs6c.bin), первая установка

Установка и восстановление через загрузчик Realtek:

1. Подключите ПК к LAN-порту и задайте статический адрес `192.168.1.2/24`.
2. Удерживайте Reset при включении питания около 5–10 секунд, пока TFTP-восстановление Realtek не начнёт отвечать на `192.168.1.6`.
3. Загрузите `factory-cs6c.bin` в бинарном режиме:

```sh
tftp 192.168.1.6
binary
put openwrt-25.12-snapshot-r0-b5d9aadb-rtl8197d-generic-beeline_smartbox-n300-squashfs-factory-cs6c.bin
```

4. Дождитесь записи во flash и перезагрузки. Адрес LAN по умолчанию: `192.168.1.1`.

**Не прошивайте образ `cs6c` в Smart Box One:** он записывается с адреса 0x10000, поверх калибровок и настроек в разметке D-Link или поверх загрузчика Sercomm.

### Откуда ставятся пакеты

Образы, собранные через `.github/workflows/build.yml`, ставят пакеты с GitHub Pages того же форка: `https://<владелец>.github.io/<репозиторий>/<коммит>/`. У каждой сборки своя папка (`scripts/publish-feed.sh`), списки пакетов подписаны ключом из секрета `APK_PRIVATE_KEY`, его открытая часть лежит в `public-key.pem`.

## GitHub Actions

Рабочий процесс один, `.github/workflows/build.yml`:

| № | Задание | Когда | Что делает |
|---|---|---|---|
| 1 | `check` | каждый push в `main` и каждый pull request | `bash -n`, shellcheck, структура репозитория, поиск секретов |
| 2 | `build` | push в `main`, где изменилась не только документация, или кнопка «Run workflow» | образы Smart Box One для всех загрузчиков и пакеты, `scripts/check-lexra.sh` |
| 3 | `publish` | после удачной сборки | пакеты на GitHub Pages |

Образы N300 там не собираются, для них есть `scripts/build.sh`. Dependabot (`.github/dependabot.yml`) раз в неделю проверяет версии действий.

## Использованные проекты

Указаны только проекты, которые действительно клонировались или упоминались при подготовке порта.

- OpenWrt: [https://github.com/openwrt/openwrt](https://github.com/openwrt/openwrt)
- Фид пакетов OpenWrt: [https://git.openwrt.org/feed/packages.git](https://git.openwrt.org/feed/packages.git)
- LuCI: [https://git.openwrt.org/project/luci.git](https://git.openwrt.org/project/luci.git)
- Фид routing: [https://git.openwrt.org/feed/routing.git](https://git.openwrt.org/feed/routing.git)
- Фид telephony: [https://git.openwrt.org/feed/telephony.git](https://git.openwrt.org/feed/telephony.git)
- Фид video: [https://github.com/openwrt/video](https://github.com/openwrt/video)
- Linux: [https://github.com/torvalds/linux](https://github.com/torvalds/linux)
- leon-wbr/openwrt-totolink-n302r — рецепт OpenWrt 25.12 + Linux 6.18 и патчи Lexra-тулчейна: [https://github.com/leon-wbr/openwrt-totolink-n302r](https://github.com/leon-wbr/openwrt-totolink-n302r)
- jnilo1/rtl8196e-linux — платформа и драйверы Linux 6.18 для RTL819x: [https://github.com/jnilo1/rtl8196e-linux](https://github.com/jnilo1/rtl8196e-linux)
- aerospeedsta/dsl2750u-linux — кэш/TLB RLX5281 и исправления rtlwifi для big-endian: [https://github.com/aerospeedsta/dsl2750u-linux](https://github.com/aerospeedsta/dsl2750u-linux)
- ADCDS/linux-intelbras-iwe3000n-v1 — PCIe-контроллер RTL819x: [https://github.com/ADCDS/linux-intelbras-iwe3000n-v1](https://github.com/ADCDS/linux-intelbras-iwe3000n-v1)
- hackpascal/lede-rtl8196c — поддержка таргета Realtek: [https://github.com/hackpascal/lede-rtl8196c](https://github.com/hackpascal/lede-rtl8196c)
- Vyacheslav-S/openwrt-rtk819 — дерево OpenWrt на Realtek SDK для RTL819xD: [https://github.com/Vyacheslav-S/openwrt-rtk819](https://github.com/Vyacheslav-S/openwrt-rtk819)
- crackcraft/openwrt-RTL819xD: [https://github.com/crackcraft/openwrt-RTL819xD](https://github.com/crackcraft/openwrt-RTL819xD)
- st1cklett/Beeline-Smartbox-n300vpn: [https://github.com/st1cklett/Beeline-Smartbox-n300vpn](https://github.com/st1cklett/Beeline-Smartbox-n300vpn)
- podkop: [https://github.com/itdoginfo/podkop](https://github.com/itdoginfo/podkop)
- podkop-engine: [https://github.com/podkop-net/podkop-engine](https://github.com/podkop-net/podkop-engine)

## Лицензия

GPL-2.0-only, как у OpenWrt. См. [LICENSE](LICENSE).
