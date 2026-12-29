# USB-модемы

[English](usb-modems.md)

✅ работал на роутере. 🧪 модель есть в драйвере или подходит к нему, на роутере не проверена.

| | Чип или производитель | Модемы | Драйвер | Пакеты |
|---|---|---|---|---|
| ✅ | Qualcomm MDM9215 | ZTE MF823, со слов пользователя | `cdc_ether` | `kmod-usb-net-cdc-ether`, `usb-modeswitch` |
| 🧪 | HiSilicon Balong | Huawei E3372h с прошивкой HiLink | `cdc_ether` | те же |
| 🧪 | Qualcomm, режим QMI | ZTE MF820D, MF821D, MF667; Quectel EC21, EC25, EP06, EM12, RM500Q; SIMCom SIM7600; Sierra MC7304, MC7354, MC7455; Dell DW5821e | `qmi_wwan` | `luci-proto-qmi`, `usb-modeswitch` |
| 🧪 | любые, режим RNDIS | модемы и телефоны, которые видны как сетевая карта RNDIS | `rndis_host` | `kmod-usb-net-rndis`, `usb-modeswitch` |
| 🧪 | любые, режим PPP | старые 3G-модемы ZTE, Huawei и других | `option` | `luci-proto-3g`, `usb-modeswitch` |
| 🧪 | любые, режим MBIM | модули LTE и 5G для ноутбуков в режиме MBIM | `cdc_mbim` | `luci-proto-mbim`, `usb-modeswitch`, есть после 0.0.7 |
| 🧪 | любые, режим NCM | Huawei E3372s | `huawei_cdc_ncm`, `cdc_ncm` | `luci-proto-ncm`, `usb-modeswitch`, есть после 0.0.7 |
| 🧪 | Apple | iPhone в режиме модема | `ipheth` | `kmod-usb-net-ipheth`, `usbmuxd`, есть после 0.0.7 |

Всего драйвер `option` знает около 1600 вариантов модемов, `qmi_wwan` около 450.

## Готовый набор

Если тип модема неизвестен, поставить всё сразу. Подходит для большинства ZTE, Huawei и Android-телефонов в режиме USB-модема:

```
apk update
apk add kmod-usb-net-rndis usb-modeswitch kmod-usb-net-huawei-cdc-ncm
```

`kmod-usb-net-cdc-ether` ставится вместе с `kmod-usb-net-rndis`. Huawei в режиме NCM, например E3372s, нужен ещё `luci-proto-ncm`, он есть после 0.0.7. Huawei с прошивкой HiLink он не нужен.

## Модем с `cdc_ether` или RNDIS

Такой модем сам выходит в сеть и раздаёт адрес, как маленький роутер.

1. Поставить пакеты: `apk update`, затем `apk add kmod-usb-net-cdc-ether usb-modeswitch`, для RNDIS вместо первого `kmod-usb-net-rndis`.
2. Подключить модем, подождать минуту.
3. «Сеть» → «Интерфейсы» → «Добавить новый интерфейс»: протокол «DHCP-клиент», устройство `usb0` или `eth` с новым номером, зона firewall `wan`.

На Android-телефоне сначала подключить кабель, потом включить «USB-модем».

Если у модема адрес `192.168.1.1`, сменить адрес роутера: сети не должны совпадать.

## iPhone

Пакеты есть после 0.0.7. На роутере не проверено.

1. `apk update`, затем `apk add kmod-usb-net-ipheth usbmuxd`.
2. На iPhone включить «Режим модема», подключить его кабелем, разблокировать и нажать «Доверять».
3. Добавить интерфейс, как в пункте 3 выше: протокол «DHCP-клиент», устройство `eth` с новым номером, зона `wan`.

Если сети нет: поставить `libimobiledevice-utils`, разблокировать iPhone и выполнить `idevicepair pair`.

## Питание

Модему нужно много тока. Если он пропадает под нагрузкой, подключить его через USB-хаб со своим питанием.
