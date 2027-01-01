# Как собрать сторонний пакет

[English](building-packages.en.md)

Для людей и для LLM-агентов (Claude Code, Kilo, Cursor и других). Агенту достаточно этой страницы: выполнять команды как есть, порядок важен.

## Что знать заранее

| № | Факт | Что из него следует |
|---|---|---|
| 1 | Процессор Lexra RLX5281, big-endian MIPS-I, без FPU | программы `mips`, `mipsel` и `mips_24kc` с других сайтов не запустятся. Всё собирать из исходников |
| 2 | В процессоре нет `lwl`, `lwr`, `swl`, `swr` | подходят только исправленные GCC, Go и Rust из этого репозитория. Результат проверяет скрипт |
| 3 | Памяти 64 МБ, свободно около 20 МБ | программа, которой нужно больше 15–20 МБ, рискованна. Go ограничивать через `GOMEMLIMIT` и `GOGC` |
| 4 | Во флеше свободно около 7 МБ | смотреть на размер во флеше, а не на размер файла. См. [Большая программа](#большая-программа) |
| 5 | Таргет `rtl8197d/generic`, архитектура `mips_lx5280`, musl, ядро 6.18.68, пакеты `apk` | файлы `.ipk` и SDK с openwrt.org не подходят |
| 6 | Модуль ядра подходит только к прошивке из той же сборки | свой `kmod-*` на релиз не ставить, а добавить в [сборку прошивки](#добавить-пакет-в-сборку) |

Правила для агента:

- Не ставить на роутер то, что не прошло [проверку](#проверить-до-роутера).
- Не использовать `--force-*`, не заменять на роутере `kernel`, `base-files`, `busybox`, `netifd`, `firewall4` и пакеты Wi-Fi.
- Не писать в `mtd`. Для установки пакетов это никогда не нужно.
- Дерево OpenWrt держать в томе Docker, а не в папке Windows: там теряются права на запуск, ссылки и регистр в именах файлов.
- Не публиковать ключи, пароли и копии настроек роутера.

## Собрать

Нужен Docker, 4 ГБ памяти для него и 25 ГБ на диске. Окружение: [`docker/Dockerfile`](../docker/Dockerfile), Ubuntu 24.04, как в CI.

```sh
git clone https://github.com/krant0r/openwrt-rtl8197d.git
cd openwrt-rtl8197d
docker build -t sbx-build docker
docker volume create sbx-work
docker run -d --name sbx-build -v sbx-work:/work sbx-build sleep infinity
docker exec sbx-build git clone --depth 1 https://github.com/krant0r/openwrt-rtl8197d.git /work/repo
```

В Git Bash на Windows сначала выполнить `export MSYS_NO_PATHCONV=1`.

Собрать пакет, для примера `umbim`. Имя то же, что для `apk add`, можно указать несколько:

```sh
docker exec sbx-build bash /work/repo/docker/build-package.sh umbim
docker cp sbx-build:/work/repo/out ./out
```

Первый запуск собирает ещё и компилятор: около 50 минут на обычном ПК, если `sources.openwrt.org` отвечает быстро, а на медленной загрузке дольше. Следующие идут минуты, для Go и Rust первый раз дольше. Запускать в фоне и читать журнал:

```sh
docker exec -d sbx-build bash -c 'bash /work/repo/docker/build-package.sh umbim > /work/build.log 2>&1; echo "EXIT $?" >> /work/build.log'
docker exec sbx-build tail -n 5 /work/build.log
```

`EXIT 0` значит, что пакет собран и запрещённых инструкций в нём нет. Неудачный шаг скрипт повторяет в один поток с полным журналом, причина написана выше последнего `Error`.

Скрипт [`docker/build-package.sh`](../docker/build-package.sh) готовит дерево через `scripts/setup-openwrt.sh`, берёт конфигурацию прошивки, один раз собирает компилятор, а потом только названные пакеты командой `make package/…/compile`.

## Пакета нет в фидах

Проверить, нет ли его уже: `docker exec sbx-build bash -c 'cd /work/repo/openwrt && ./scripts/feeds search ИМЯ'`.

Если нет, написать рецепт `package/<раздел>/<имя>/Makefile` в `/work/repo` и запустить скрипт с этим именем. За основу взять ближайший пример:

| № | Что | Пример |
|---|---|---|
| 1 | Go | [`package/vpn/wireproxy-awg`](../package/vpn/wireproxy-awg/Makefile) |
| 2 | Большая программа на Go в сжатом образе | [`package/vpn/tailsocks`](../package/vpn/tailsocks/Makefile) |
| 3 | Скрипты со службой | [`package/wan-shaper`](../package/wan-shaper) |
| 4 | Страница LuCI | [`package/network/services/luci-app-zapret2`](../package/network/services/luci-app-zapret2) |
| 5 | Изменённый рецепт из фида | [`feeds-overlay/packages/net/tailscale`](../feeds-overlay/packages/net/tailscale/Makefile): путь тот же, что в фиде |

- Версию и `PKG_HASH` закрепить: `curl -L <адрес> | sha256sum`.
- Для Go указать `PKG_BUILD_FLAGS:=no-mips16` и `golang1.27/host` или `golang/host` в `PKG_BUILD_DEPENDS`.
- В рецептах и скриптах концы строк LF.
- После установки служба должна быть выключена или безвредна и не должна слушать все адреса.
- Код на C, который читает из пакетов и файлов числа по 16 и 32 бита: учитывать порядок big-endian и невыровненные адреса.

### Большая программа

1. Убрать лишние функции: теги сборки в Go, `--disable-…` в C. Tailscale так уменьшился с 33 до 17 МБ.
2. Проверить размер во флеше. Файловая система флеша сжимает кусками по 4 КБ, хуже, чем `xz`:
   ```sh
   docker exec sbx-build bash -c 'cd /work/repo/openwrt && mkdir -p /tmp/f && cp ПРОГРАММА /tmp/f/ && staging_dir/host/bin/mkfs.jffs2 -b -e 64KiB -r /tmp/f -o /tmp/f.img && stat -c %s /tmp/f.img'
   ```
3. Всё ещё велика: положить её в пакет образом squashfs и подключать в скрипте службы, как сделано в `tailscale` и `tailsocks`. Это экономит ещё треть. Нужен `kmod-loop`.
4. UPX не использовать: он распаковывает всю программу в память.
5. Последнее средство: [флешка](smartbox-one.md#пакеты-и-настройки-на-флешке).

## Проверить до роутера

Инструкции скрипт уже проверил. Теперь запустить программу на ПК. `qemu` покажет неудачную сборку и нехватку библиотек, но не скорость, не память и не инструкции, которых нет только у Lexra:

```sh
docker exec sbx-build bash -c '
  cd /work/repo/openwrt
  root=$(mktemp -d)
  staging_dir/host/bin/apk extract --allow-untrusted --destination "$root" /work/repo/out/umbim-*.apk
  mkdir -p "$root/lib" "$root/usr/lib"
  cp -a staging_dir/toolchain-*/lib/*.so* staging_dir/target-*/root-*/lib/*.so* "$root/lib/" 2>/dev/null
  cp -a staging_dir/target-*/root-*/usr/lib/*.so* "$root/usr/lib/" 2>/dev/null
  qemu-mips-static -L "$root" "$root/sbin/umbim"'
```

Если здесь `Illegal instruction` или `Segmentation fault`, на роутер не нести. Модули ядра так не проверить.

## Проверить на роутере

```sh
scp -O out/ИМЯ-*.apk root@192.168.1.1:/tmp/
ssh root@192.168.1.1
df -h /overlay; free                          # место и память до установки
apk add --allow-untrusted /tmp/ИМЯ-*.apk      # зависимости берутся из репозитория релиза
free; df -h /overlay                          # после
logread | tail -n 30; dmesg | tail -n 20      # нет "Illegal instruction", "Oops", "Out of memory"
```

Если при работающей программе `free` показывает в `available` меньше 8 МБ, роутер станет нестабильным. Удалить: `apk del ИМЯ`.

Обновление прошивки удаляет поставленные пакеты, настройки остаются.

## Проверить аппаратный блок

Чип умеет часть работы без процессора: коммутатор, NAT, шифрование Wi-Fi. Прежде чем писать драйвер к новому блоку, проверить тестовым модулем, что блок есть и что он быстрее процессора. Пример: [`docker/hwprobe`](../docker/hwprobe/hwprobe.c), блок шифрования AES по адресу `0x1800c000`.

1. Найти адреса и порядок включения в исходниках Realtek SDK: `bspchip.h`, `rtl865xc_asicregs.h`, драйвер блока. Посмотреть в `Kconfig`, для каких чипов он: в SDK лежат драйверы и для чужих.
2. Собрать модуль. Ядро должно быть той же версии и с той же строкой `vermagic`, что на роутере:
   ```sh
   docker exec sbx-build bash /work/repo/docker/hwprobe/build.sh
   docker cp sbx-build:/work/repo/docker/hwprobe/hwprobe.ko .
   ssh root@192.168.1.1 'cat > /tmp/hwprobe.ko' < hwprobe.ko
   ```
3. Запускать по шагам и читать `dmesg` после каждого. Модуль всегда выгружается сам, ошибка `No such device` от `insmod` здесь нормальна:

   | № | Шаг | Что делает | Что смотреть |
   |---|---|---|---|
   | 1 | `insmod /tmp/hwprobe.ko stage=0` | только читает регистры тактирования | роутер жив |
   | 2 | `stage=1` | включает тактирование, по очереди пробует остальные биты тактирования и читает регистры | после сброса не всё нули. Если везде нули, блока, скорее всего, нет, дальше не идти |
   | 3 | `stage=2` | пишет в регистры блока и читает обратно | значения сохранились |
   | 4 | `stage=3` | шифрует эталонный блок NIST, потом меряет скорость на 64, 1024 и 16368 байтах, блоком и процессором | `CORRECT` и скорость |

4. Сравнить с процессором на том размере данных, который будет в работе. На коротких кусках подготовка часто дороже расчёта.
5. Проверить, нужны ли эти режимы программе. Блок с AES-CBC не ускорит AES-GCM и ChaCha20, а на них работают TLS 1.3, WireGuard и Tailscale.

Результат этого примера: регистры читаются нулями с любым битом тактирования, а запись в них останавливает роутер. Драйвер в SDK рассчитан на RTL8198, RTL8198C и RTL8881A, в настройках SDK для RTL8197D он не включён, заводское ядро D-Link к этим адресам не обращается. Вывод: на RTL8197D этого блока нет, AES для VPN и TLS считает процессор. Повторять `stage=2` на нём не нужно.

Правила:

- Перед `stage=2` предупредить владельца: запись в чужой адрес или ошибка в обмене с памятью останавливает роутер целиком. Во флеш ничего не пишется, после перезагрузки всё как было.
- В модуле: предел ожидания в каждом цикле, сброс блока перед освобождением памяти, возврат регистров тактирования.
- Замер до 10 секунд на режим. Загрузку процессора смотреть в `top` на самом роутере, скорость сети мерить `iperf3` между двумя компьютерами, а не на роутере.
- Аппаратный NAT: та же скорость при процессоре 3–20% вместо 90–100% значит, что поток идёт через чип.

## Сторожевой таймер

Он есть в прошивке всегда, отдельно включать не надо: драйвер [`rtl819x_wdt`](../target/linux/rtl8197d/files-6.18/drivers/watchdog/rtl819x_wdt.c), таймер кормит `procd`.

| № | Что случилось | Что будет |
|---|---|---|
| 1 | ядро упало с `panic` | перезагрузка примерно через секунду. Причина остаётся в памяти и печатается при следующем запуске, искать в `dmesg` строку `previous panic` |
| 2 | роутер завис намертво, не отвечает даже на ping | перезагрузка примерно через 11 минут: проверено двумя зависаниями, питание трогать не надо |
| 3 | зависла одна программа | перезагрузки не будет, таймер кормят дальше |

Строке `last reset` в `dmesg` не верить: с загрузчиком D-Link и после сторожевого таймера там `power-on / pin reset`. Сам сброс виден по `uptime`. Во время опасных проверок таймер не останавливать.

## Добавить пакет в сборку

1. Рецепт положить в `package/` или `feeds-overlay/`, строку `CONFIG_PACKAGE_<имя>=m` в [`configs/github-build.packages`](../configs/github-build.packages). `=m` это отдельный пакет, `=y` добавляет его в прошивку всем: только для маленького и нужного многим.
2. Push в `main` форка запускает [сборку](../.github/workflows/build.yml) прошивки и всех пакетов.
3. Добавить его в [список пакетов](packages.md) и в таблицу [README](../README.md#что-работает), на обоих языках: что проверено на роутере и какие есть ограничения. Потом обновить номера строк: `python3 scripts/number-tables.py README.md README.en.md docs/packages*.md`.

## Ошибки

| № | Сообщение | Причина |
|---|---|---|
| 1 | `unknown package, or its dependencies cannot be met` | неверное имя, или зависимости нет для этого таргета. Смотреть `grep -A20 "Package: ИМЯ$" openwrt/tmp/.packageinfo` |
| 2 | `FORBIDDEN … lwl/lwr/swl/swr` | в программе свой ассемблер, готовая библиотека или другой компилятор. Выключить ассемблер для MIPS |
| 3 | `hash mismatch` | `PKG_HASH` от другой версии |
| 4 | `unable to select packages … kernel=…` в `apk add` | модуль не из той сборки, что прошивка |
| 5 | `Illegal instruction` только на роутере | в коде инструкции MIPS32. Посмотреть через `mips-openwrt-linux-musl-objdump -d` и собрать компилятором из этого дерева |
| 6 | `Killed` во время сборки | Docker не хватило памяти: `docker exec -e JOBS=2 sbx-build …` |

Убрать за собой, когда всё готово: `docker rm -f sbx-build; docker volume rm sbx-work; docker rmi sbx-build`. В томе лежит компилятор, без него следующая сборка начнётся с начала.
