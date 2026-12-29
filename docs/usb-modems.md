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
| 🧪 | any, MBIM mode | LTE and 5G modules for laptops in the MBIM mode | `cdc_mbim` | `luci-proto-mbim`, `usb-modeswitch`, since 0.0.8 |
| 🧪 | any, NCM mode | Huawei E3372s | `huawei_cdc_ncm`, `cdc_ncm` | `luci-proto-ncm`, `usb-modeswitch`, since 0.0.8 |
| 🧪 | Apple | iPhone with Personal Hotspot | `ipheth` | `kmod-usb-net-ipheth`, `usbmuxd`, since 0.0.8 |

The `option` driver knows about 1600 variants of modems, `qmi_wwan` about 450.

## What the firmware already has

After 0.0.8 the drivers and programs for all modes of the table, except the iPhone, are in the firmware. Nothing has to be installed.

There is also a ready interface `modem`: DHCP, firewall zone `wan`. It fits Huawei HiLink, ZTE with `cdc_ether`, RNDIS modems and Android phones:

1. Plug in the modem, wait a minute. With a phone plug in the cable first, then switch on USB tethering.
2. Network → Interfaces: `modem` gets an address and the internet works.

Without a modem LuCI says that the device of this interface is not present. This is normal.

A modem without a page of its own (NCM, QMI, MBIM, PPP) needs the APN of the operator, so its interface is added by hand, see below.

- **Cable and modem together:** the cable is first, `modem` has the metric 40. The router moves to the modem when WAN loses its address or its cable. If the provider just has no internet, it does not switch.
- **A second modem** stays `usb0` or `eth` with a number, add an interface for it.
- **Your own interface for `usb0` or `eth` with a number** works after an update as before: the router does not rename such a device.

## Firmware 0.0.8 and older

There is no ready interface, and the packages have to be installed. This needs internet by cable or Wi-Fi:

```
apk update
apk add kmod-usb-net-rndis usb-modeswitch kmod-usb-net-huawei-cdc-ncm
```

Then Network → Interfaces → Add new interface: protocol "DHCP client", device `usb0` or `eth` with a new number, firewall zone `wan`. Without internet take the packages from the file `…_packages.zip` of the same release, the command is in the [release notes](https://github.com/krant0r/openwrt-rtl8197d/releases/tag/v0.0.8). Install them again after a firmware update.

## Models

Reported by users to work with these drivers on plain OpenWrt:

| Vendor | Models | On the Smart Box One |
|---|---|---|
| ZTE | MF823 | ✅ works, reported by a user |
| ZTE | MF825, MF79, MF920RU | 🧪 not tested |
| Huawei | E3372, E8372, E5573, E8278, E5785 | 🧪 not tested |

E5573, E5785 and MF920RU are pocket routers with their own Wi-Fi and battery, they are connected with a USB cable. One model can have different firmware, so the driver may differ.

## Huawei: HiLink or NCM

| | HiLink | NCM |
|---|---|---|
| How to tell | the modem has its own page, usually `http://192.168.8.1` | no page of its own |
| Example | E3372h | E3372s |
| Who makes the connection | the modem | the router |
| Interface | the ready `modem` | add one: protocol "NCM", device `/dev/cdc-wdm0` or `/dev/ttyUSB0`, APN of the operator, zone `wan` |

The firmware of an E3372 can be changed, so go by the page of the modem, not by its name.

If the address of the modem is `192.168.1.1`, change the address of the router: the networks must differ.

## iPhone

The packages are available since 0.0.8. Not tested on a router. They are not in the firmware: they need OpenSSL, 1.8 MB. An iPhone has its own driver `ipheth`, and `usbmuxd` is needed for the "Trust" step.

1. `apk update`, then `apk add kmod-usb-net-ipheth usbmuxd`.
2. On the iPhone switch on Personal Hotspot, plug in the cable, unlock it and tap "Trust".
3. The interface `modem` works by itself. In 0.0.8 add one: protocol "DHCP client", device `eth` with a new number, zone `wan`.

If there is no network: install `libimobiledevice-utils`, unlock the iPhone and run `idevicepair pair`.

## The modem does not appear

1. `logread | grep -iE "usb|cdc|rndis|ncm|ipheth"`: shows whether the router found the device and which driver took it.
2. `ip link`: there must be a `modem0`, `wwan0`, `usb0` or a new `eth`.
3. The device is seen only as storage: unplug the modem and plug it in again. In 0.0.8 and older check that `usb-modeswitch` is installed.
4. With a phone check that USB tethering is on and that the cable carries data, not only power.

## Power

A modem takes much current. If it disappears under load, connect it through a USB hub with its own power supply.
