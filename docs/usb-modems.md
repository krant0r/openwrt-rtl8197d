# USB modems

[Русский](usb-modems.ru.md)

✅ worked on the router. 🧪 the driver lists the model or fits it, not tested on the router.

| | Chip or vendor | Modems | Driver | Packages |
|---|---|---|---|---|
| ✅ | Qualcomm MDM9215 | ZTE MF823, reported by a user | `cdc_ether` | `kmod-usb-net-cdc-ether`, `usb-modeswitch` |
| 🧪 | HiSilicon Balong | Huawei E3372h with the HiLink firmware | `cdc_ether` | the same |
| 🧪 | Qualcomm, QMI mode | ZTE MF820D, MF821D, MF667; Quectel EC21, EC25, EP06, EM12, RM500Q; SIMCom SIM7600; Sierra MC7304, MC7354, MC7455; Dell DW5821e | `qmi_wwan` | `luci-proto-qmi`, `usb-modeswitch` |
| 🧪 | any, RNDIS mode | modems and phones that look like an RNDIS network card | `rndis_host` | `kmod-usb-net-rndis`, `usb-modeswitch` |
| 🧪 | any, PPP mode | old 3G modems by ZTE, Huawei and others | `option` | `luci-proto-3g`, `usb-modeswitch` |
| 🧪 | any, MBIM mode | LTE and 5G modules for laptops in the MBIM mode | `cdc_mbim` | `luci-proto-mbim`, `usb-modeswitch`, after 0.0.7 |
| 🧪 | any, NCM mode | Huawei E3372s | `huawei_cdc_ncm`, `cdc_ncm` | `luci-proto-ncm`, `usb-modeswitch`, after 0.0.7 |
| 🧪 | Apple | iPhone with Personal Hotspot | `ipheth` | `kmod-usb-net-ipheth`, `usbmuxd`, after 0.0.7 |

The `option` driver knows about 1600 variants of modems, `qmi_wwan` about 450.

## Ready set

If the type of the modem is not known, install all of it. It fits most ZTE, Huawei and Android phones with USB tethering:

```
apk update
apk add kmod-usb-net-rndis usb-modeswitch kmod-usb-net-huawei-cdc-ncm
```

`kmod-usb-net-cdc-ether` comes with `kmod-usb-net-rndis`. A Huawei in the NCM mode, such as E3372s, also needs `luci-proto-ncm`, available after 0.0.7. A Huawei with the HiLink firmware does not.

## A modem with `cdc_ether` or RNDIS

Such a modem connects by itself and gives out an address like a small router.

1. Install the packages: `apk update`, then `apk add kmod-usb-net-cdc-ether usb-modeswitch`, for RNDIS `kmod-usb-net-rndis` instead of the first one.
2. Plug in the modem, wait a minute.
3. Network → Interfaces → Add new interface: protocol "DHCP client", device `usb0` or `eth` with a new number, firewall zone `wan`.

On an Android phone plug in the cable first, then switch on USB tethering.

If the address of the modem is `192.168.1.1`, change the address of the router: the networks must differ.

## iPhone

The packages are available after 0.0.7. Not tested on a router.

1. `apk update`, then `apk add kmod-usb-net-ipheth usbmuxd`.
2. On the iPhone switch on Personal Hotspot, plug in the cable, unlock it and tap "Trust".
3. Add an interface as in step 3 above: protocol "DHCP client", device `eth` with a new number, zone `wan`.

If there is no network: install `libimobiledevice-utils`, unlock the iPhone and run `idevicepair pair`.

## Power

A modem takes much current. If it disappears under load, connect it through a USB hub with its own power supply.
