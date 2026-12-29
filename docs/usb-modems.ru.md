# USB-модемы

[English](usb-modems.md)

✅ работал на роутере. 🧪 модель есть в драйвере или подходит к нему, на роутере не проверена.

| | Чип или производитель | Модемы | Драйвер | Пакеты |
|---|---|---|---|---|
| ✅ | Qualcomm MDM9215 | ZTE MF823, со слов пользователя, версия 0.0.3 | `cdc_ether` | `kmod-usb-net-cdc-ether`, `usb-modeswitch` |
| 🧪 | HiSilicon Balong | Huawei E3372h с прошивкой HiLink | `cdc_ether` | те же |
| 🧪 | Qualcomm, режим QMI | ZTE MF820D, MF821D, MF667; Quectel EC21, EC25, EP06, EM12, RM500Q; SIMCom SIM7600; Sierra MC7304, MC7354, MC7455; Dell DW5821e | `qmi_wwan` | `luci-proto-qmi`, `usb-modeswitch` |
| 🧪 | любые, режим RNDIS | модемы и телефоны, которые видны как сетевая карта RNDIS | `rndis_host` | `kmod-usb-net-rndis`, `usb-modeswitch` |
| 🧪 | любые, режим PPP | старые 3G-модемы ZTE, Huawei и других | `option` | `luci-proto-3g`, `usb-modeswitch` |
| ⬜ | режимы MBIM и NCM, в том числе Huawei E3372s | | драйверы есть | программ для подключения (`umbim`, `comgt-ncm`) в сборке нет |

Всего драйвер `option` знает около 1600 вариантов модемов, `qmi_wwan` около 450.

## Модем с `cdc_ether` или RNDIS

Такой модем сам выходит в сеть и раздаёт адрес, как маленький роутер.

1. Поставить пакеты: `apk update`, затем `apk add kmod-usb-net-cdc-ether usb-modeswitch`, для RNDIS вместо первого `kmod-usb-net-rndis`.
2. Подключить модем, подождать минуту.
3. «Сеть» → «Интерфейсы» → «Добавить новый интерфейс»: протокол «DHCP-клиент», устройство `usb0` или `eth` с новым номером, зона firewall `wan`.

Если у модема адрес `192.168.1.1`, сменить адрес роутера: сети не должны совпадать.

Модему нужно много тока. Если он пропадает под нагрузкой, подключить его через USB-хаб со своим питанием.
