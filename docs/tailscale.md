# Tailscale и tailsocks

[English](tailscale.en.md)

Оба пакета соединяют роутер с сетью Tailscale или со своим сервером Headscale.

| № | | `tailscale` | `tailsocks` |
|---|---|---|---|
| 1 | Что даёт | роутер становится узлом сети | прокси SOCKS5 и HTTP через выходной узел |
| 2 | Приём | 0,17 МБ/с | 0,04–0,08 МБ/с |
| 3 | Отдача | 0,27 МБ/с | 0,02 МБ/с |
| 4 | Флеш | 5 МБ | 6 МБ |
| 5 | Память | около 20 МБ | около 20 МБ |

Скорость ограничивает процессор. Для обычного интернета через VPN лучше [WireGuard или AmneziaWG](../README.md#что-работает). Tailscale подходит, чтобы зайти на роутер издалека. Вместе оба пакета во флеш не помещаются.

## Установка Tailscale

```sh
apk update
apk add tailscale
tailscale up --accept-dns=false
```

Команда напечатает ссылку для входа. Для Headscale добавить `--login-server=https://адрес-сервера`.

`--accept-dns=false` оставляет DNS роутера прежним.

## Firewall

Без этих правил роутер видит другие узлы, а они его нет. Последнее правило открывает порт 41641 для прямого соединения, без него всё идёт через медленные серверы Tailscale.

```sh
uci set firewall.tailscale=zone
uci set firewall.tailscale.name='tailscale'
uci set firewall.tailscale.device='tailscale0'
uci set firewall.tailscale.input='ACCEPT'
uci set firewall.tailscale.output='ACCEPT'
uci set firewall.tailscale.forward='REJECT'
uci set firewall.tailscale.masq='1'
uci set firewall.tailscale.mtu_fix='1'
uci set firewall.ts_out=forwarding
uci set firewall.ts_out.src='lan'
uci set firewall.ts_out.dest='tailscale'
uci set firewall.ts_in=forwarding
uci set firewall.ts_in.src='tailscale'
uci set firewall.ts_in.dest='lan'
uci set firewall.ts_udp=rule
uci set firewall.ts_udp.name='Allow-Tailscale'
uci set firewall.ts_udp.src='wan'
uci set firewall.ts_udp.proto='udp'
uci set firewall.ts_udp.dest_port='41641'
uci set firewall.ts_udp.target='ACCEPT'
uci commit firewall
/etc/init.d/firewall reload
```

После этого на роутер и LuCI пускают со всех узлов вашей сети Tailscale. Ограничить доступ можно в правилах Tailscale (ACL).

## Доступ к домашней сети

`tailscale set --advertise-routes=192.168.1.0/24`, затем разрешить маршрут в панели Tailscale или на сервере Headscale. Проверен доступ к самому роутеру по `192.168.1.1`.

## Выходной узел

- Включить: `tailscale set --exit-node=100.64.0.1 --exit-node-allow-lan-access=true`. Без второго параметра пропадёт доступ к роутеру из домашней сети.
- Выключить: `tailscale set --exit-node=`

Проверен интернет самого роутера. Для домашних устройств не проверено.

## Удаление

`apk del tailscale`. Ключи остаются в `/etc/tailscale`, эту папку удалить вручную. Правила firewall: `uci delete firewall.tailscale` и то же для `ts_out`, `ts_in`, `ts_udp`, затем `uci commit firewall`.

## tailsocks

Прокси для отдельных программ: остальной интернет идёт как раньше. Открывается через 40 секунд после запуска.

`apk update && apk add tailsocks`, затем подставить свой узел, ключ и пароль:

```sh
uci set tailsocks.settings.enabled='1'
uci set tailsocks.settings.exit_node='100.64.0.1'
uci set tailsocks.settings.authkey='KEY'
uci set tailsocks.settings.socks_addr='192.168.1.1:5040'
uci set tailsocks.settings.auth_password='PASSWORD'
uci commit tailsocks
/etc/init.d/tailsocks restart
```

В программе указать прокси `192.168.1.1`, порт `5040`, имя `tailsocks` и свой пароль. Для Headscale есть параметр `login_server`. Все параметры описаны в `/etc/config/tailsocks`.

Страницы открываются 2–17 секунд, первый запрос иногда не проходит. Годится для редких запросов, не для видео и загрузок.
