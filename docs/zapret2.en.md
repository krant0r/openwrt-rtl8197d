# zapret2

[Русский](zapret2.md)

[zapret2](https://github.com/bol-van/zapret2) changes the first packets of a connection so that the DPI of the provider does not recognize it. It is not a VPN: your address stays the same and no server is needed. If the provider blocks the address of a site, zapret2 does not help, use a VPN.

The package has the original program by bol-van, version 1.0.9, with its own scripts. The LuCI page was made in this fork. After the installation zapret2 is off.

## Install

In LuCI: System → Software, update the lists, install `luci-app-zapret2`. Or over SSH:

```sh
apk update
apk add luci-app-zapret2
```

The page: Services → zapret2. If it is missing, log out of LuCI and log in again.

![The zapret2 page](images/zapret2.en.png)

## Find a strategy

The strategy depends on the provider, there is none that fits everyone.

1. At the bottom of the page enter a site that is blocked for you, without `https://`. Press **Find a strategy**.
2. Working strategies show up in the list at once. Wait for the end, from some minutes to an hour, or press **Stop** when some are found. zapret2 is stopped meanwhile, the internet works.
3. Press **Use** next to a strategy. It goes to the "Strategy" field for port 443.
4. Tick **Enable** and press **Save**.
5. Open the site on a device behind the router. If it does not open, try another strategy. One strategy does not fit every site.

The first packet of a browser is longer than that of the search, so some of the found strategies do not work with it. Of those tested here `multidisorder` was the best. This one opened YouTube, Instagram and X with the provider where the router was tested, you can put it into the profile of port 443 instead:

```
--filter-tcp=443 <HOSTLIST> --payload=tls_client_hello --lua-desync=fake:blob=fake_default_tls:tcp_md5:tls_mod=rnd,dupsid:repeats=4 --lua-desync=multidisorder:pos=1,midsld --new
```

The search checks HTTPS with TLS 1.2. For HTTP, TLS 1.3 and QUIC run `/opt/zapret2/blockcheck2.sh` over SSH, after `/etc/init.d/zapret2 stop`.

## Which sites

| # | Mode | What it does |
|---|---|---|
| 1 | all sites | the simplest one, but it can break sites that worked before |
| 2 | only the sites of the list | changes connections to these sites and their subdomains only. **An empty list means all sites** |
| 3 | the list, and add blocked sites automatically | adds a site after some failed connections |
| 4 | only the IP addresses of `zapret-ip.txt` | other sites go directly. **With an empty list zapret2 does nothing**, see below |

The exceptions are not used with "all sites".

For the last mode put your addresses and networks, one per line, into `/opt/zapret2/ipset/zapret-ip-user.txt` and load them:

```sh
/opt/zapret2/ipset/create_ipset.sh
```

A plain restart of zapret2 does not read a changed list. After a reboot of the router the list is loaded by itself. A firmware update keeps `zapret-ip-user.txt`, but not `zapret-ip.txt`, which the scripts of the author make.

## Hardware NAT

Leave it on. The first 20 packets of a TCP connection and the first 5 UDP packets on ports 80 and 443 go through the processor, then the chip takes the connection.

Leave `FLOWOFFLOAD` in the file as `donttouch`.

## Limits

- Many new connections at once load the CPU: with zapret2 the router opens about 40 HTTPS connections per second, without it more than 300. Open connections are not slowed down. The `ipset` mode has less load: other addresses do not go through the program.
- `oob` strategies change the start of a connection, when the name of the site is not known yet. They work only with "all sites" and `ipset`.
- IPv6 is not processed by default, as in the original: `DISABLE_IPV6=1`.
- LuaJIT does not work on this processor, the package uses the plain Lua 5.4.
- A firmware update removes the package, install it again. The settings stay, also after the package is removed: they are in `/opt/zapret2`. **Install the package before the next firmware update:** without it a second update deletes these files.
- Video, QUIC, phones and Podkop at the same time are not tested.

## Files and commands

| # | What | Where |
|---|---|---|
| 1 | Settings | `/opt/zapret2/config`, the original ones in `config.default` |
| 2 | Sites and exceptions | `/opt/zapret2/ipset/zapret-hosts-user.txt`, `zapret-hosts-user-exclude.txt` |
| 3 | Stop, start | `/etc/init.d/zapret2 stop`, `start` |
| 4 | Firewall rules | `nft list table inet zapret2` |
| 5 | Remove | `apk del luci-app-zapret2 zapret2` |

All options: [manual of the author](https://github.com/bol-van/zapret2/blob/master/docs/manual.en.md).
