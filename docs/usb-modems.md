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

## Ready set

If the type of the modem is not known, install all of it. It fits most ZTE, Huawei and Android phones with USB tethering:

```
apk update
apk add kmod-usb-net-rndis usb-modeswitch kmod-usb-net-huawei-cdc-ncm
```

| Package | What for |
|---|---|
| `kmod-usb-net-rndis` | an Android phone with USB tethering and RNDIS modems. `kmod-usb-net-cdc-ether` comes with it, ZTE MF823 and Huawei HiLink use that one |
| `usb-modeswitch` | many modems first look like a USB stick or a CD with drivers. It switches them to the modem mode |
| `kmod-usb-net-huawei-cdc-ncm` | driver for a Huawei in the NCM mode. Without `luci-proto-ncm` there is no connection, see below |

Models this set is used for on plain OpenWrt, reported by a user:

| Vendor | Models | On the Smart Box One |
|---|---|---|
| ZTE | MF823 | ✅ works, reported by a user |
| ZTE | MF825, MF79, MF920RU | 🧪 not tested |
| Huawei | E3372, E5573, E8278, E5785 | 🧪 not tested |

E5573, E5785 and MF920RU are pocket routers with their own Wi-Fi and battery, they are connected with a USB cable. One model can have different firmware, so the driver may differ: the set installs all of the usual ones.

Good to know:

- **These packages are not in the firmware,** they have to be installed. This needs internet by cable or Wi-Fi.
- **Without internet:** the packages are in the file `…_packages.zip` of the same release, the command is in the [release notes](https://github.com/krant0r/openwrt-rtl8197d/releases/tag/v0.0.8). Only packages of the same firmware version fit.
- **After a firmware update** install the packages again. The settings of the interface are kept.

## Huawei: HiLink or NCM

| | HiLink | NCM |
|---|---|---|
| How to tell | the modem has its own page, usually `http://192.168.8.1` | no page of its own |
| Example | E3372h | E3372s |
| Who makes the connection | the modem | the router |
| What to install | the ready set is enough | also `luci-proto-ncm`, `comgt-ncm` comes with it. Since 0.0.8 |
| Protocol of the interface | "DHCP client" | "NCM", enter the APN of the operator |

The firmware of an E3372 can be changed, so go by the page of the modem, not by its name.

## A modem with `cdc_ether` or RNDIS

Such a modem connects by itself and gives out an address like a small router.

1. Install the packages: `apk update`, then `apk add kmod-usb-net-cdc-ether usb-modeswitch`, for RNDIS `kmod-usb-net-rndis` instead of the first one.
2. Plug in the modem, wait a minute.
3. Network → Interfaces → Add new interface: protocol "DHCP client", device `usb0` or `eth` with a new number, firewall zone `wan`.

On an Android phone plug in the cable first, then switch on USB tethering.

If the address of the modem is `192.168.1.1`, change the address of the router: the networks must differ.

## iPhone

The packages are available since 0.0.8. Not tested on a router. The ready set above does not fit an iPhone: it has its own driver `ipheth`, and `usbmuxd` is needed for the "Trust" step.

1. `apk update`, then `apk add kmod-usb-net-ipheth usbmuxd`.
2. On the iPhone switch on Personal Hotspot, plug in the cable, unlock it and tap "Trust".
3. Add an interface as in step 3 above: protocol "DHCP client", device `eth` with a new number, zone `wan`.

If there is no network: install `libimobiledevice-utils`, unlock the iPhone and run `idevicepair pair`.

## The modem does not appear

1. `logread | grep -iE "usb|cdc|rndis|ncm|ipheth"`: shows whether the router found the device and which driver took it.
2. `ip link`: there must be a `usb0`, `wwan0` or a new `eth`.
3. The device is seen only as storage: check that `usb-modeswitch` is installed, unplug the modem and plug it in again.
4. With a phone check that USB tethering is on and that the cable carries data, not only power.

## Power

A modem takes much current. If it disappears under load, connect it through a USB hub with its own power supply.
