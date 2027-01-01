# Tailscale and tailsocks

[Русский](tailscale.md)

Both packages connect the router to a Tailscale network or to a Headscale server of your own.

| # | | `tailscale` | `tailsocks` |
|---|---|---|---|
| 1 | What it gives | the router becomes a node of the network | SOCKS5 and HTTP proxy through an exit node |
| 2 | Down | 0.17 MB/s | 0.04–0.08 MB/s |
| 3 | Up | 0.27 MB/s | 0.02 MB/s |
| 4 | Flash | 5 MB | 6 MB |
| 5 | Memory | about 20 MB | about 20 MB |

The CPU limits the speed. For everyday internet over a VPN better use [WireGuard or AmneziaWG](../README.en.md#what-works). Tailscale is good for reaching the router from far away. The flash has no room for both packages.

## Install Tailscale

```sh
apk update
apk add tailscale
tailscale up --accept-dns=false
```

The command prints a link for the login. For Headscale add `--login-server=https://address-of-the-server`.

`--accept-dns=false` leaves the DNS of the router as it is.

## Firewall

Without these rules the router sees the other nodes, but they do not see the router. The last rule opens port 41641 for a direct connection, without it everything goes through the slow servers of Tailscale.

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

After this all nodes of your Tailscale network can reach the router and LuCI. Limit the access in the rules of Tailscale (ACL).

## Access to the home network

`tailscale set --advertise-routes=192.168.1.0/24`, then allow the route in the Tailscale console or on the Headscale server. Access to the router itself by `192.168.1.1` is tested.

## Exit node

- On: `tailscale set --exit-node=100.64.0.1 --exit-node-allow-lan-access=true`. Without the second option the home network loses access to the router.
- Off: `tailscale set --exit-node=`

The internet of the router itself is tested. For the devices at home it is not.

## Remove

`apk del tailscale`. The keys stay in `/etc/tailscale`, remove this directory by hand. Firewall rules: `uci delete firewall.tailscale` and the same for `ts_out`, `ts_in`, `ts_udp`, then `uci commit firewall`.

## tailsocks

A proxy for single programs: all other traffic goes as before. It opens 40 seconds after the start.

`apk update && apk add tailsocks`, then put in your node, key and password:

```sh
uci set tailsocks.settings.enabled='1'
uci set tailsocks.settings.exit_node='100.64.0.1'
uci set tailsocks.settings.authkey='KEY'
uci set tailsocks.settings.socks_addr='192.168.1.1:5040'
uci set tailsocks.settings.auth_password='PASSWORD'
uci commit tailsocks
/etc/init.d/tailsocks restart
```

In the program set the proxy `192.168.1.1`, port `5040`, user name `tailsocks` and your password. For Headscale there is the option `login_server`. All options are described in `/etc/config/tailsocks`.

Pages open in 2–17 seconds, the first request fails sometimes. Good for a request now and then, not for video and downloads.
