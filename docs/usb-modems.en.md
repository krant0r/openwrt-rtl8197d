# USB modems

[Русский](usb-modems.md)

## How to connect

Since version 0.0.9:

| What you connect | What is in the firmware | What to install | What to set up |
|---|---|---|---|
| Huawei HiLink, ZTE with `cdc_ether`, RNDIS modems | everything | nothing | nothing, the interface `modem` is ready |
| Android phone | everything | nothing | switch on USB tethering on the phone |
| A stick without a page of its own: NCM, QMI, MBIM, PPP | everything | nothing | [add an interface with the APN](#a-modem-without-a-page-of-its-own-ncm-qmi-mbim-ppp) |
| iPhone | the interface `modem` | `kmod-usb-net-ipheth`, `usbmuxd` | [tap "Trust"](#iphone) |

All packages of the firmware: [list](packages.en.md).

## A modem with its own page, and an Android phone

Such a modem connects by itself and gives out an address like a small router. The firmware has the interface `modem` for it: DHCP, firewall zone `wan`.

1. Plug in the modem, wait a minute. With a phone plug in the cable first, then switch on USB tethering.
2. Network → Interfaces: `modem` gets an address and the internet works.
3. If a PIN or an APN is needed: open the page of the modem, for Huawei usually `http://192.168.8.1`, and enter it there.

Without a modem LuCI says that the device of this interface is not present. This is normal.

- **Cable and modem together:** the cable is first, `modem` has the metric 40. The router moves to the modem when WAN loses its address or its cable. If the provider just has no internet, it does not switch.
- **A second modem** stays `usb0` or `eth` with a number, add an interface for it.
- **Your own interface for `usb0` or `eth` with a number** works after an update as before: the router does not rename such a device.

If the address of the modem is `192.168.1.1`, change the address of the router: the networks must differ.

## A modem without a page of its own: NCM, QMI, MBIM, PPP

The router makes the connection, so it needs the APN of the operator.

1. Plug in the modem, wait a minute.
2. Network → Interfaces → Add new interface, name for example `lte`, protocol from the table.
3. Choose the device, enter the APN and, if needed, the PIN.
4. On the tab "Firewall Settings" choose the zone `wan`, save and apply.

| Mode | Protocol | Device |
|---|---|---|
| NCM, for example Huawei E3372s | NCM | `/dev/cdc-wdm0`, if it is missing `/dev/ttyUSB0` |
| QMI | QMI Cellular | `/dev/cdc-wdm0` |
| MBIM | MBIM Cellular | `/dev/cdc-wdm0` |
| PPP, old 3G | UMTS/GPRS/EV-DO | `/dev/ttyUSB0`, if it does not work the next number |

The driver shows the mode of the modem: `logread | grep -iE "ncm|qmi|mbim|option"`.

## Models

Reported by users to work with these drivers on plain OpenWrt:

| Vendor | Models | On the Smart Box One |
|---|---|---|
| ZTE | MF823 | ✅ works, reported by a user |
| ZTE | MF825, MF79, MF920RU | 🧪 not tested |
| Huawei | E3372, E8372, E5573, E8278, E5785 | 🧪 not tested |

E5573, E5785 and MF920RU are pocket routers with their own Wi-Fi and battery, they are connected with a USB cable. One model can have different firmware, so the driver may differ.

### By chip and driver

✅ worked on the router. 🧪 the driver lists the model or fits it, not tested on the router.

| | Chip or vendor | Modems | Driver | Packages for 0.0.8 and older |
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

## Huawei: HiLink or NCM

| | HiLink | NCM |
|---|---|---|
| How to tell | the modem has its own page, usually `http://192.168.8.1` | no page of its own |
| Example | E3372h | E3372s |
| Who makes the connection | the modem | the router |
| Interface | the ready `modem` | add one with the protocol "NCM", [how](#a-modem-without-a-page-of-its-own-ncm-qmi-mbim-ppp) |

The firmware of an E3372 can be changed, so go by the page of the modem, not by its name.

## iPhone

The packages are available since 0.0.8. Not tested on a router. They are not in the firmware: they need OpenSSL, 1.8 MB. Take the internet for the installation by cable or Wi-Fi. An iPhone has its own driver `ipheth`, and `usbmuxd` is needed for the "Trust" step.

1. `apk update`, then `apk add kmod-usb-net-ipheth usbmuxd`.
2. On the iPhone switch on Personal Hotspot, plug in the cable, unlock it and tap "Trust".
3. The interface `modem` works by itself. In 0.0.8 add one: protocol "DHCP client", device `eth` with a new number, zone `wan`.

If there is no network: install `libimobiledevice-utils`, unlock the iPhone and run `idevicepair pair`.

## The modem does not appear

1. `logread | grep -iE "usb|cdc|rndis|ncm|ipheth"`: shows whether the router found the device and which driver took it.
2. `ip link`: there must be a `modem0`, `wwan0`, `usb0` or a new `eth`.
3. The device is seen only as storage: unplug the modem and plug it in again. In 0.0.8 and older check that `usb-modeswitch` is installed.
4. With a phone check that USB tethering is on and that the cable carries data, not only power.

## Firmware 0.0.8 and older

There is no ready interface, and the packages have to be installed. This needs internet by cable or Wi-Fi:

```
apk update
apk add kmod-usb-net-rndis usb-modeswitch kmod-usb-net-huawei-cdc-ncm
```

Then Network → Interfaces → Add new interface: protocol "DHCP client", device `usb0` or `eth` with a new number, firewall zone `wan`. Without internet take the packages from the file `…_packages.zip` of the same release, the command is in the [release notes](https://github.com/krant0r/openwrt-rtl8197d/releases/tag/v0.0.8). Install them again after a firmware update.

## Power

A modem takes much current. If it disappears under load, connect it through a USB hub with its own power supply.
