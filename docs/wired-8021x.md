# 802.1X on Ethernet ports

[Русский](wired-8021x.ru.md)

802.1X is a login for a network cable. The packages `wired-8021x` and `luci-app-wired-8021x` give the router two roles:

- **Client.** The router logs in to the network of a provider or an office through its WAN port.
- **Protected port.** A device on a LAN port gets into your network only after a RADIUS server has accepted it.

Nothing is switched on after the installation.

```sh
apk update
apk add luci-app-wired-8021x luci-i18n-wired-8021x-ru
```

`hostapd` and `wpa_supplicant` are in the image already (`wpad-mesh-mbedtls`). The small `wpad-basic` variants are not enough.

## Setup in LuCI

Open **Network → Wired 802.1X**. The table at the top shows the state of every port.

**The router logs in:** choose the port, usually `wan`, the method (PEAP in most networks), the user name and the password. Upload the CA certificate if you have it. Without it the router cannot tell a false server from the real one, and a false server can get the password.

**Devices log in on a port:**

1. Open LuCI over Wi-Fi or another port. **Do not choose the port you manage the router through**: it closes as soon as you save.
2. Add a port, choose it in the list, and enter the address and the secret of the RADIUS server. The server must be reachable without this port.
3. Add the router as a client of the RADIUS server, with the same secret.
4. Switch it on and save.

If you lose access to the page while you save, wait for a minute and a half: LuCI takes the change back when the browser cannot reach the router any more.

## Setup with uci

Client:

```sh
uci set wired8021x.wan=client
uci set wired8021x.wan.enabled='1'
uci set wired8021x.wan.ifname='wan'
uci set wired8021x.wan.eap='PEAP'          # PEAP, TTLS, TLS or MD5
uci set wired8021x.wan.phase2='MSCHAPV2'
uci set wired8021x.wan.identity='user'
uci set wired8021x.wan.password='password'
uci set wired8021x.wan.ca_cert='/etc/luci-uploads/ca.pem'
uci commit wired8021x
/etc/init.d/wired-8021x reload
```

TLS takes `client_cert`, `priv_key` and `priv_key_pwd` instead of the password. `anonymous_identity` is the name sent without encryption.

Protected port:

```sh
uci set wired8021x.lan4=port
uci set wired8021x.lan4.enabled='1'
uci set wired8021x.lan4.ifname='lan4'
uci set wired8021x.lan4.network='lan'
uci set wired8021x.lan4.auth_server='192.168.1.10'
uci set wired8021x.lan4.auth_port='1812'
uci set wired8021x.lan4.auth_secret='secret'
uci set wired8021x.lan4.reauth_period='3600'   # seconds, 0: never
uci commit wired8021x
/etc/init.d/wired-8021x reload
```

State and log:

```sh
ubus call wired8021x status
logread | grep -E 'wired-8021x|hostapd|wpa_supplicant'
```

To open all ports without 802.1X again: `/etc/init.d/wired-8021x release`, then `/etc/init.d/wired-8021x disable`. While the ports are switched on in the config, `release` alone lasts only until the next start of the service.

## How it works

The switch forwards frames between LAN ports by itself and cannot lock a port, so a closed port has to be out of the bridge. netifd has a setting for this, `option auth '1'` of a device: it keeps the port out of its bridge until somebody says that the login was successful, and takes it out again when the link is lost. The port stays in the port list of the bridge.

- The init script sets this option in `/etc/config/network` for every port that is switched on, with the mark `dot1x`, and removes it when the port is switched off. An `auth` option of your own is not touched.
- `hostapd` talks to the device and to the RADIUS server.
- A small program (`watch.uc`) gets the events of `hostapd` over ubus, checks the state every 2 seconds, and tells netifd. It also asks a new device to log in, because `hostapd` itself waits until the device speaks first.
- An nftables rule drops everything that a closed port sends to the router itself.

A port is closed at boot, when the cable is pulled out, after a logoff, after a failed repeated check, when `hostapd` or `watch.uc` dies, and when the service is stopped. It is also closed when it is switched on but its settings are wrong, for example without a secret.

## Limits

- **The first device opens the port for everybody behind it.** With a switch or a hub on the port, all its devices are in the network. This is port-based 802.1X. The port closes when no logged-in device is left.
- A device behind such a switch can leave without a loss of the link. The port notices this only at the next repeated check, so keep `reauth_period` short there.
- If the RADIUS server does not answer at a repeated check, the port closes, about 70 seconds after the check began. A device that has gone away closes the port after about 90 seconds.
- If `watch.uc` is killed, a logoff is not noticed for about a second, until it runs again. netifd still closes the port on a loss of the link.
- Only ports of a bridge without VLAN filtering can be protected. For any other port the service writes `NOT protected` to the log and LuCI shows it in red. That port is left as it was.
- VLANs assigned by the RADIUS server, a guest network and a login by MAC address are not supported.
- 802.1X does not encrypt the cable. Somebody who puts a hub between the device and the router can use the open port.
- A change of one port starts `hostapd` again, so the devices on all protected ports have to log in again.
- Devices log in by themselves after a restart. After a wrong password the next attempt can take a minute.
- The MD5 method has no encrypted channel and does not check the server.

## Tested

On a Smart Box One with PEAP and FreeRADIUS 3.2: no login, wrong password, rechecks with traffic, unplugging, a killed hostapd, a password changed on the server, a reboot, and the router as a client on WAN. After a reboot the port opens only when the RADIUS server can be reached: over the Wi-Fi client of the router this took about 80 seconds. TTLS, TLS and MD5 were tested only in containers.
