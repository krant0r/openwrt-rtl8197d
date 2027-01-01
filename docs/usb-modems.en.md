# USB modems

[Русский](usb-modems.md)

## How to connect

| # | What you connect | What is in the firmware | What to install | What to set up |
|---|---|---|---|---|
| 1 | Huawei HiLink, ZTE with `cdc_ether`, RNDIS modems | everything | nothing | nothing, the interface `modem` is ready |
| 2 | Android phone | everything | nothing | switch on USB tethering on the phone |
| 3 | A stick without a page of its own: NCM, QMI, MBIM, PPP | everything | nothing | [add an interface with the APN](#a-modem-without-a-page-of-its-own-ncm-qmi-mbim-ppp) |
| 4 | iPhone | the interface `modem` | `kmod-usb-net-ipheth`, `usbmuxd` | [tap "Trust"](#iphone) |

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

| # | Mode | Protocol | Device |
|---|---|---|---|
| 1 | NCM, for example Huawei E3372s | NCM | `/dev/cdc-wdm0`, if it is missing `/dev/ttyUSB0` |
| 2 | QMI | QMI Cellular | `/dev/cdc-wdm0` |
| 3 | MBIM | MBIM Cellular | `/dev/cdc-wdm0` |
| 4 | PPP, old 3G | UMTS/GPRS/EV-DO | `/dev/ttyUSB0`, if it does not work the next number |

The driver shows the mode of the modem: `logread | grep -iE "ncm|qmi|mbim|option"`.

## Models

These work with the same drivers on plain OpenWrt:

| # | Vendor | Models | On the Smart Box One |
|---|---|---|---|
| 1 | ZTE | MF823 | ✅ works |
| 2 | ZTE | MF825, MF79, MF920RU | 🧪 not tested |
| 3 | Huawei | E3372, E8372, E5573, E8278, E5785 | 🧪 not tested |

E5573, E5785 and MF920RU are pocket routers with their own Wi-Fi and battery, they are connected with a USB cable. One model can have different firmware, so the driver may differ.

### By chip and driver

✅ worked on the router. 🧪 the driver lists the model or fits it, not tested on the router.

| # | | Chip or vendor | Modems | Driver |
|---|---|---|---|---|
| 1 | ✅ | Qualcomm MDM9215 | ZTE MF823 | `cdc_ether` |
| 2 | 🧪 | HiSilicon Balong | Huawei E3372h with the HiLink firmware | `cdc_ether` |
| 3 | 🧪 | Qualcomm, QMI mode | ZTE MF820D, MF821D, MF667; Quectel EC21, EC25, EP06, EM12, RM500Q; SIMCom SIM7600; Sierra MC7304, MC7354, MC7455; Dell DW5821e | `qmi_wwan` |
| 4 | 🧪 | any, RNDIS mode | modems and phones that look like an RNDIS network card | `rndis_host` |
| 5 | 🧪 | any, PPP mode | old 3G modems by ZTE, Huawei and others | `option` |
| 6 | 🧪 | any, MBIM mode | LTE and 5G modules for laptops in the MBIM mode | `cdc_mbim` |
| 7 | 🧪 | any, NCM mode | Huawei E3372s | `huawei_cdc_ncm`, `cdc_ncm` |
| 8 | 🧪 | Apple | iPhone with Personal Hotspot | `ipheth` |

The `option` driver knows about 1600 variants of modems, `qmi_wwan` about 450.

## Huawei: HiLink or NCM

| # | | HiLink | NCM |
|---|---|---|---|
| 1 | How to tell | the modem has its own page, usually `http://192.168.8.1` | no page of its own |
| 2 | Example | E3372h | E3372s |
| 3 | Who makes the connection | the modem | the router |
| 4 | Interface | the ready `modem` | add one with the protocol "NCM", [how](#a-modem-without-a-page-of-its-own-ncm-qmi-mbim-ppp) |

The firmware of an E3372 can be changed, so go by the page of the modem, not by its name.

## iPhone

Not tested with a real iPhone, the programs and the driver start on the router. These are separate packages: 0.3 MB of flash and 2 MB of memory. They are built with mbedTLS of the firmware, no OpenSSL is needed. Take the internet for the installation by cable or Wi-Fi. An iPhone has its own driver `ipheth`, and `usbmuxd` is needed for the "Trust" step.

1. `apk update`, then `apk add kmod-usb-net-ipheth usbmuxd`.
2. On the iPhone switch on Personal Hotspot, plug in the cable, unlock it and tap "Trust".
3. The interface `modem` works by itself.

If there is no network: install `libimobiledevice-utils` (0.6 MB more), unlock the iPhone and run `idevicepair pair`.

## A modem page in LuCI

The package `luci-app-5gmodem-lite` shows the signal and the operator, reads SMS and selects bands. It takes the drivers from the firmware. It is a separate program with updates of its own, so it is not in the firmware. A modem works without it. **Even without a modem the package uses 20% of the CPU**, and 3 MB of flash and 6 MB of memory.

1. Save the settings: "System" → "Backup / Flash Firmware".
2. Download `luci-app-5gmodem-lite-….apk` from the [page of the author](https://github.com/fildunsky/luci-app-5gmodem/releases/latest), put it into `/tmp` of the router.
3. `apk update && apk add --allow-untrusted /tmp/luci-app-5gmodem-lite-*.apk`, then log in to LuCI again.

What the package changes in the router:

- it adds a firewall rule for IPv6, four domains of connectivity checks to the DNS, nine services, the package source of the author and its key;
- it watches the internet itself: it may switch the main uplink and reconnect the Wi-Fi client. This can be switched off on its settings page;
- it does not change the networks, Wi-Fi and the interface `modem` during the installation.

`apk del luci-app-5gmodem-lite` leaves the rule, the domains, the key and the source. It is easier to restore the saved settings, then remove `/etc/apk/keys/5gmodem.pem` and the line with `fildunsky` in `/etc/apk/repositories.d/customfeeds.list`.

## The modem does not appear

1. `logread | grep -iE "usb|cdc|rndis|ncm|ipheth"`: shows whether the router found the device and which driver took it.
2. `ip link`: there must be a `modem0`, `wwan0`, `usb0` or a new `eth`.
3. The device is seen only as storage: unplug the modem and plug it in again.
4. With a phone check that USB tethering is on and that the cable carries data, not only power.

## Power

A modem takes much current. If it disappears under load, connect it through a USB hub with its own power supply.
