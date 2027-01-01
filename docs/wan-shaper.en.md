# Upload limit in the switch

[Русский](wan-shaper.md)

When an upload takes the whole line, a queue grows in the modem or at the provider, and the ping grows with it. A limit a bit below the speed of the line keeps that queue empty. The switch of the RTL8197D can limit what a port sends, and it does so for hardware NAT too.

## Setup

```sh
apk update
apk add luci-app-wan-shaper luci-i18n-wan-shaper-ru
```

1. Measure the upload speed without the limit.
2. "Network" → "Upload limit": enter 90–95 % of it, in kbit/s, and enable.

The same without LuCI:

```sh
uci set wan-shaper.main.upload=46000
uci set wan-shaper.main.enabled=1
uci commit wan-shaper
service wan-shaper reload
```

Nothing is limited until it is enabled.

## Measured

Laptop → router → WAN through hardware NAT.

| # | Limit | Upload | Ping during the upload | CPU |
|---|---|---|---|---|
| 1 | none | 97.1 Mbit/s | 8–91 ms | 17 % |
| 2 | 30 Mbit/s | 29.3 Mbit/s | not measured | not measured |
| 3 | 20 Mbit/s | 19.7 Mbit/s | 8–9 ms | 19 % |
| 4 | 5 Mbit/s | 5.0 Mbit/s | 25–35 ms | 8 % |

The download stayed at 94.7 Mbit/s. The limit is there again after a lost link, a restart of the network and a reboot. A wrong value sets no limit and writes a line into the system log.

## Limit or SQM

| # | | Upload limit | SQM |
|---|---|---|---|
| 1 | Works together with hardware NAT | yes | no |
| 2 | Limits the download | no | yes |
| 3 | Shares the speed fairly between devices | no | yes |
| 4 | Work for the processor | none for hardware NAT | all the traffic |

Use only one of them on an interface. If SQM already has its queue there, the limit is not set and the system log says so.

## Limits

- Steps of 64 kbit/s, rounded down, at least 64 kbit/s.
- The whole port has one limit and one queue: a big upload and a call share it. At a few Mbit/s a full queue of the switch itself is noticeable, see the ping at 5 Mbit/s.
- Traffic that passes the processor (Wi-Fi, VPN, the router itself) is limited to the same speed by the kernel first, its queue holds up to 50 ms.
- With PPPoE the port is still `wan`, not `pppoe-wan`.
- The packages with their dependencies take about 0.25 MB of flash: `tc-tiny` 0.16 MB, `kmod-sched-core` 0.09 MB. The modules of `kmod-sched-core` take about 0.15 MB of RAM. SQM needs both as well.

## Without the package

The driver offloads the usual TBF of `tc`, on every port. `offloaded` in the output means that the switch does it:

```sh
tc qdisc replace dev wan root handle 1: tbf rate 20mbit burst 25000 latency 50ms
tc qdisc show dev wan
ethtool -S wan | grep wfqrcrp
tc qdisc del dev wan root
```

The low 14 bits of `asic_wfqrcrp` are the rate in units of 64 kbit/s, 16383 is "no limit". Only a TBF at the root is offloaded, without `overhead`, `mpu` and `linklayer atm`. `peakrate` and `burst` apply to the processor only. The counters of `tc -s` do not contain the traffic of hardware NAT, `ip -s link show wan` does.
