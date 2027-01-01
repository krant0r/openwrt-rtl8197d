# Building third-party packages

[Русский](building-packages.md)

For people and for LLM agents (Claude Code, Kilo, Cursor and others). An agent can work from this page alone: run the commands as they are, the order matters.

## What to know first

| # | Fact | What follows |
|---|---|---|
| 1 | CPU Lexra RLX5281, big-endian MIPS-I, no FPU | `mips`, `mipsel` and `mips_24kc` programs from other sites do not run. Build everything from source |
| 2 | The CPU has no `lwl`, `lwr`, `swl`, `swr` | Only the patched GCC, Go and Rust of this repository are suitable. The script checks the result |
| 3 | 64 MB of memory, about 20 MB free | A program that needs more than 15–20 MB is risky. Limit Go with `GOMEMLIMIT` and `GOGC` |
| 4 | About 7 MB of flash free | Look at the size in the flash, not at the size of the file. See [A large program](#a-large-program) |
| 5 | Target `rtl8197d/generic`, architecture `mips_lx5280`, musl, kernel 6.18.71, `apk` packages | `.ipk` files and the SDK from openwrt.org are not suitable |
| 6 | A kernel module fits only the firmware of the same build | Do not install your own `kmod-*` on a release. Add it to the [firmware build](#add-the-package-to-the-builds) |

Rules for an agent:

- Do not install on the router anything that did not pass [the checks](#check-before-the-router).
- Do not use `--force-*`, do not replace `kernel`, `base-files`, `busybox`, `netifd`, `firewall4` or Wi-Fi packages on the router.
- Do not write to `mtd`. Installing packages never needs it.
- Keep the OpenWrt tree in a Docker volume, not in a Windows folder: Windows loses execute bits, symbolic links and case in file names.
- Do not publish keys, passwords and backups of the router.

## Build

Needs Docker with 4 GB of memory and 25 GB of disk. The environment: [`docker/Dockerfile`](../docker/Dockerfile), Ubuntu 24.04 as in the CI.

```sh
git clone https://github.com/krant0r/openwrt-rtl8197d.git
cd openwrt-rtl8197d
docker build -t sbx-build docker
docker volume create sbx-work
docker run -d --name sbx-build -v sbx-work:/work sbx-build sleep infinity
docker exec sbx-build git clone --depth 1 https://github.com/krant0r/openwrt-rtl8197d.git /work/repo
```

In Git Bash on Windows first run `export MSYS_NO_PATHCONV=1`.

Build a package, `umbim` as an example. The name is the one for `apk add`, several names are possible:

```sh
docker exec sbx-build bash /work/repo/docker/build-package.sh umbim
docker cp sbx-build:/work/repo/out ./out
```

The first run also builds the compiler: about 50 minutes on an ordinary PC when `sources.openwrt.org` answers quickly, longer on slow downloads. The next ones take minutes, for Go and Rust longer the first time. Run it in the background and read the log:

```sh
docker exec -d sbx-build bash -c 'bash /work/repo/docker/build-package.sh umbim > /work/build.log 2>&1; echo "EXIT $?" >> /work/build.log'
docker exec sbx-build tail -n 5 /work/build.log
```

`EXIT 0` means that it is built and has no forbidden instructions. The script repeats a failed step with one job and a full log, the cause is above the last `Error`.

The script [`docker/build-package.sh`](../docker/build-package.sh) prepares the tree with `scripts/setup-openwrt.sh`, takes the configuration of the firmware, builds the compiler once and then only the named packages with `make package/…/compile`.

## A package that the feeds do not have

Is it there already: `docker exec sbx-build bash -c 'cd /work/repo/openwrt && ./scripts/feeds search NAME'`.

If not, write a recipe `package/<section>/<name>/Makefile` in `/work/repo` and run the script with its name. Take the nearest example:

| # | Kind | Example |
|---|---|---|
| 1 | Go | [`package/vpn/wireproxy-awg`](../package/vpn/wireproxy-awg/Makefile) |
| 2 | A large Go program as a compressed image | [`package/vpn/tailsocks`](../package/vpn/tailsocks/Makefile) |
| 3 | Scripts with a service | [`package/wan-shaper`](../package/wan-shaper) |
| 4 | LuCI page | [`package/network/services/luci-app-zapret2`](../package/network/services/luci-app-zapret2) |
| 5 | Changed recipe of a feed | [`feeds-overlay/packages/net/tailscale`](../feeds-overlay/packages/net/tailscale/Makefile): the same path as in the feed |

- Pin the version and `PKG_HASH`: `curl -L <address> | sha256sum`.
- For Go set `PKG_BUILD_FLAGS:=no-mips16` and `golang1.27/host` or `golang/host` in `PKG_BUILD_DEPENDS`.
- Recipes and scripts need LF line ends.
- A service must be off or harmless after the installation, and must not listen on all addresses.
- C code that reads 16 and 32 bit values from packets or files: mind the big-endian order and unaligned addresses.

### A large program

1. Leave out functions: build tags in Go, `--disable-…` in C. Tailscale went from 33 to 17 MB.
2. Check the size in the flash. The flash file system packs in pieces of 4 KB, worse than `xz`:
   ```sh
   docker exec sbx-build bash -c 'cd /work/repo/openwrt && mkdir -p /tmp/f && cp PROGRAM /tmp/f/ && staging_dir/host/bin/mkfs.jffs2 -b -e 64KiB -r /tmp/f -o /tmp/f.img && stat -c %s /tmp/f.img'
   ```
3. Still too large: put it into the package as a squashfs image and mount it in the init script, as `tailscale` and `tailsocks` do. Saves another third. Needs `kmod-loop`. Use blocks of 32 KB (`-b 32k`): when memory is short, the router reads the program back from the flash page by page and unpacks a whole block for 4 KB. With 128 KB `tailsocks` did not start in two minutes, with 32 KB it starts in 37 s.
4. Do not use UPX: it unpacks the whole program into memory.
5. The last resort is a [USB drive](smartbox-one.md#пакеты-и-настройки-на-флешке) (in Russian).

## Check before the router

The script has checked the instructions. Now start the program on the PC. `qemu` shows a broken build and missing libraries, but not the speed, the memory and the instructions that only Lexra lacks:

```sh
docker exec sbx-build bash -c '
  cd /work/repo/openwrt
  root=$(mktemp -d)
  staging_dir/host/bin/apk extract --allow-untrusted --destination "$root" /work/repo/out/umbim-*.apk
  mkdir -p "$root/lib" "$root/usr/lib"
  cp -a staging_dir/toolchain-*/lib/*.so* staging_dir/target-*/root-*/lib/*.so* "$root/lib/" 2>/dev/null
  cp -a staging_dir/target-*/root-*/usr/lib/*.so* "$root/usr/lib/" 2>/dev/null
  qemu-mips-static -L "$root" "$root/sbin/umbim"'
```

`Illegal instruction` or `Segmentation fault` here: do not take it to the router. Kernel modules cannot be tested this way.

## Check on the router

```sh
scp -O out/NAME-*.apk root@192.168.1.1:/tmp/
ssh root@192.168.1.1
df -h /overlay; free                          # space and memory before
apk add --allow-untrusted /tmp/NAME-*.apk     # dependencies come from the repository of the release
free; df -h /overlay                          # after
logread | tail -n 30; dmesg | tail -n 20      # no "Illegal instruction", "Oops", "Out of memory"
```

If `free` shows less than 8 MB in `available` while the program works, the router will become unstable. Remove it: `apk del NAME`.

An update of the firmware removes installed packages, the settings stay.

## Test a hardware block

The chip does some work without the CPU: the switch, NAT, Wi-Fi encryption. Before writing a driver for another block, use a test module to see that the block exists and is faster than the CPU. Example: [`docker/hwprobe`](../docker/hwprobe/hwprobe.c), the AES block at `0x1800c000`.

1. Find the addresses and the start sequence in the Realtek SDK: `bspchip.h`, `rtl865xc_asicregs.h`, the driver of the block. Check in `Kconfig` which chips it is for: the SDK also carries drivers of other chips.
2. Build the module. The kernel must have the same version and the same `vermagic` line as the one on the router:
   ```sh
   docker exec sbx-build bash /work/repo/docker/hwprobe/build.sh
   docker cp sbx-build:/work/repo/docker/hwprobe/hwprobe.ko .
   ssh root@192.168.1.1 'cat > /tmp/hwprobe.ko' < hwprobe.ko
   ```
3. Run it step by step and read `dmesg` after each step. The module always unloads itself, so `No such device` from `insmod` is normal here:

   | # | Step | What it does | What to look at |
   |---|---|---|---|
   | 1 | `insmod /tmp/hwprobe.ko stage=0` | only reads the clock registers | the router is alive |
   | 2 | `stage=1` | turns the clock of the block on and reads the registers | not everything is zero. If all are zeroes, there is most likely no block: stop here |
   | 3 | `stage=2` | writes the registers of the block and reads them back | the values are kept |
   | 4 | `stage=3` | encrypts the NIST test block, then measures 64, 1024 and 16368 bytes with the block and with the CPU | `CORRECT` and the speed |

4. Compare with the CPU on the data size of the real program. On short pieces the preparation often costs more than the calculation.
5. Check that the program needs these modes. An AES-CBC block does not speed up AES-GCM and ChaCha20, which TLS 1.3, WireGuard and Tailscale use.

Result of this example: the registers read as zeroes, and a write to them stops the router. The driver in the SDK is made for RTL8198, RTL8198C and RTL8881A, the SDK settings for RTL8197D do not enable it, and the factory D-Link kernel does not use these addresses. So an RTL8197D has no such block and the CPU does AES for VPN and TLS. There is no need to repeat `stage=2` on it.

Rules:

- Warn the owner before `stage=2`: a write to a wrong address or a mistake in the memory transfer stops the whole router. Nothing is written to the flash, after a reboot everything is as before.
- Do not try other bits of the clock register `0xb8000010`: it also feeds the buses of Wi-Fi. After such a test and a firmware update the 5 GHz chip was gone from the bus and a reboot did not bring it back.
- After the tests check both Wi-Fi radios: `iw dev` shows a channel. If a chip is gone, switch the power off, a reboot is not enough.
- In the module: a limit in every waiting loop, a reset of the block before its memory is freed, the clock registers put back.
- Up to 10 seconds per mode. Watch the CPU with `top` on the router, measure network speed with `iperf3` between two computers, not on the router.
- Hardware NAT: the same speed at 3–20% CPU instead of 90–100% means that the stream goes through the chip.

## Watchdog

It is always in the firmware, there is nothing to turn on: the [`rtl819x_wdt`](../target/linux/rtl8197d/files-6.18/drivers/watchdog/rtl819x_wdt.c) driver, `procd` feeds the timer.

| # | What happened | What follows |
|---|---|---|
| 1 | kernel `panic` | a reboot in a few seconds. The reason is not kept, so keep `ssh root@192.168.1.1 'cat /dev/kmsg' > kmsg.txt` open during the test |
| 2 | the router is frozen and does not even answer ping | a reboot in about 11 minutes: seen after two freezes, no need to touch the power |
| 3 | one program is frozen | no reboot, the timer is still fed |

Do not trust the `last reset` line in `dmesg`: with the D-Link bootloader it says `power-on / pin reset` after the watchdog too. The restart is visible in `uptime`. Do not stop the timer during risky tests.

## Add the package to the builds

1. The recipe goes into `package/` or `feeds-overlay/`, the line `CONFIG_PACKAGE_<name>=m` into [`configs/github-build.packages`](../configs/github-build.packages). `=m` is a package, `=y` puts it into the firmware of everybody: only for small and generally needed things.
2. A push to `main` of a fork starts [the build](../.github/workflows/build.yml) of the firmware and of all packages.
3. Add it to the [list of packages](packages.en.md) and to the table in the [README](../README.en.md#what-works), in both languages: what was tested on the router, and what the limits are.

## Errors

| # | Message | Cause |
|---|---|---|
| 1 | `unknown package, or its dependencies cannot be met` | wrong name, or a dependency does not exist for this target. See `grep -A20 "Package: NAME$" openwrt/tmp/.packageinfo` |
| 2 | `FORBIDDEN … lwl/lwr/swl/swr` | the program has its own assembler, a ready library or another compiler. Switch off the assembler for MIPS |
| 3 | `hash mismatch` | `PKG_HASH` is for another version |
| 4 | `unable to select packages … kernel=…` in `apk add` | the module is from another build than the firmware |
| 5 | `Illegal instruction` on the router only | the code uses MIPS32 instructions. Look with `mips-openwrt-linux-musl-objdump -d`, and build it with the compiler of this tree |
| 6 | `Killed` during the build | not enough memory for Docker: `docker exec -e JOBS=2 sbx-build …` |

Clean up when everything is done: `docker rm -f sbx-build; docker volume rm sbx-work; docker rmi sbx-build`. The volume holds the compiler, without it the next build starts from the beginning.
