# OpenWrt 25.12 / Linux 6.18 Porting Plan: Beeline Smart Box N300 & One (Realtek RTL8197D/DL, Lexra RLX5281)

> The first plan of the port, kept for its register and memory maps. The roadmap, the driver names and the layout below are not the current state: see the [README](../README.en.md) for it.

## 1. Target Hardware

| Parameter | Beeline Smart Box (N300) | Beeline Smart Box One (AN600 / Sercomm S1010 twin) |
|---|---|---|
| OEM | Sercomm | Sercomm |
| SoC | Realtek RTL8197D @ 660 MHz (1 core) | Realtek RTL8197DL @ 700 MHz (1 core) |
| CPU Core | Lexra RLX5281 (MIPS-I big-endian, soft-float, **no** `lwl`/`lwr`/`swl`/`swr`, no `rdhwr`) | Same (RLX5281) |
| Cache / TLB | 64 KiB I-cache, 32 KiB D-cache, 32 B line, 32 TLB entries (vs RLX4181: 16 KiB / 8 KiB / 16 B line) | Same |
| RAM | 64 MiB DDR2 (`0x00000000 - 0x03FFFFFF`) | 64 MiB DDR2 (`0x00000000 - 0x03FFFFFF`) |
| Flash | 16 MiB SPI-NOR (Macronix) | 16 MiB SPI-NOR (Winbond) |
| Radio 1 (2.4 GHz) | RTL8192CE (PCIe0, `10ec:8178`/`8176`, 2x2 b/g/n) | RTL8192ER (2x2 b/g/n) |
| Radio 2 (5 GHz) | None | RTL8812AR-VN (2x2 a/n, 40 MHz) |
| Ethernet | Integrated RTL8197D 5-port 100M switch (4 LAN + 1 WAN) | Same |
| USB | 1× USB 2.0 Host (EHCI + OHCI) — **first-class requirement for extroot** | Same |
| UART | UART0 @ `0x18002000`, 38400 8N1 (`ttyS0,38400`) | Same |

---

## 2. Reference Repositories (in `refs/`)

1. **`openwrt-totolink-n302r`** (`leon-wbr/openwrt-totolink-n302r`): OpenWrt 25.12 + Linux 6.18 hybrid recipe, Lexra gcc 15 / binutils 2.45 / musl 1.2.5 patches (`980-lexra-no-lwl-lwr.patch`, `910-lexra-lx4380-no-rdhwr.patch`, removal of `300-mips_Os_cpu_rtx_cost_model.patch`).
2. **`rtl8196e-linux`** (`jnilo1/rtl8196e-linux`): Clean, from-scratch Linux 6.18 platform & drivers for RTL819x: `arch/mips/realtek/`, `c-lexra.c`, `irq-rtl819x.c`, `timer-rtl819x.c`, `8250_rtl819x.c`, `spi-rtl819x.c`, `gpio-rtl819x.c`, `rtl819x_wdt.c`, `rtl8196e-eth/` (SwCore MAC).
3. **`dsl2750u-linux`** (`aerospeedsta/dsl2750u-linux`): Mainline Linux 7.3.6 on **RLX5281** (RTL8676S) — provides RLX5281 cache/TLB (`c-rlx.c`, `tlb-r3k.c`), EHCI+OHCI USB 2.0 bring-up, and **5 critical big-endian MIPS + AP-mode fixes for mainline `rtlwifi`** (`0002-rtlwifi-rtl8192ee-mips-be-and-ap-fixes.patch`).
4. **`linux-intelbras-iwe3000n-v1`** (`ADCDS/linux-intelbras-iwe3000n-v1`): DT-based `pci-rtl819x.c` PCIe host controller driver for RTL819x + mainline `rtlwifi` + `hostapd` proof.
5. **`Vyacheslav-S_openwrt-rtk819`**: Original Realtek SDK OpenWrt 14.07 / Linux 3.10.49 tree for RTL819xD (source of truth for exact RTL8197D register addresses, IRQ routing, USB PHY init, dual-PCIe init, and `cvimg` header).

---

## 3. RTL8197D / RTL8197DL Hardware Map (Verified from `soc-rtl819xd`)

### 3.1 CPU / Toolchain (RLX5281 vs RLX4181)
- **ISA:** Both RLX4181 and RLX5281 are MIPS-I big-endian soft-float without `lwl`/`lwr`/`swl`/`swr` and without `rdhwr`.
- **Toolchain:** `970-Lexra.patch` (GCC 15.2) already defines `lx4380`, `lx5280`, and `lx5380` (`TARGET_LEXRA`). We configure OpenWrt `CPU_TYPE:=lx5280` (`-march=lx5280`) with `980-lexra-no-lwl-lwr.patch` and `910-lexra-no-rdhwr.patch`.
- **Kernel Cache/TLB diff vs RLX4181:** RLX5281 has 64 KiB I-cache, 32 KiB D-cache, 32-byte cache lines, 32 TLB entries (vs RLX4181's 16/8 KiB, 16-byte lines). Use `dsl2750u-linux` RLX5281 cache/TLB handling (`c-rlx.c` / `c-lexra.c` parameterized for 32-byte lines & RLX5281).

### 3.2 Memory & Peripheral Map (Physical base `0x18000000`, KSEG1 `0xB8000000`)
| Block | Physical Base | Size | Notes |
|---|---|---|---|
| System Controller (`sysc`) | `0x18000000` | `0x1000` | `REVR` `+0x00`, `CLK_MANAGE` `+0x10`, `USB_SIE` `+0x34`, `PIN_MUX_SEL1/2` `+0x40/+0x44`, `PCIE_PHY0/1` `+0x50/+0x54`, `USB_PHY` `+0x90` |
| Memory Controller (`memc`) | `0x18001000` | `0x100` | `MCR`, `MTCR0/1`, `PFCR` |
| SPI-NOR Controller (`spi0`) | `0x18001200` | `0x10` | Compatible with `realtek,rtl819x-spi` (`spi-rtl819x.c`) |
| UART0 (`ttyS0`) | `0x18002000` | `0x100` | `ns16550a`, `reg-shift = <2>`, 200 MHz busclk, 38400 baud |
| UART1 | `0x18002100` | `0x100` | `reg-shift = <2>` |
| INTC (`GIMR/GISR/IRR0..3`) | `0x18003000` | `0x100` | `GIMR +0x00`, `GISR +0x04`, `IRR0..3 +0x08..+0x14` |
| Timer0/1 (`TC0/TC1`) | `0x18003100` | `0x1c` | `CDBR` at `+0x18`, shared with WDT; 200 MHz busclk |
| Watchdog (`WDTCNR`) | `0x1800311c` | `0x4` | `realtek,rtl8196e-wdt` |
| GPIO (`ABCD/EFGH`) | `0x18003500` | `0x38` | `realtek,rtl8196e-gpio` |
| Ethernet / SwCore | `0x18010000` (`0x1000`), `0x1b000000` (`0x100000`), `0x1b800000` (`0x8000`) | — | Same RTL865x/RTL819x SwCore layout as `rtl8196e-eth` |
| **USB 2.0 OHCI** | `0x18020000` | `0x1000` | Shared IRQ hwirq 10; requires `synopsys_usb_patch()` PHY init (`0x18003314`, `0x180210A4`, `sysc+0x34/+0x90`) |
| **USB 2.0 EHCI** | `0x18021000` | `0xF000` | Shared IRQ hwirq 10; standard `generic-ehci` + Realtek USB PHY init |
| PCIe0 (2.4 GHz RTL8192CE) | `H_CFG 0x18B00000`, `H_EXT 0x18B01000`, `D_CFG0 0x18B10000`, `D_IO 0x18C00000` (2M), `D_MEM 0x19000000` (16M) | — | `CLK_MANAGE` bit 14 (active_pcie0), bits 12/13/16/18/19/20, bit 26 (PERST), PHY0 `sysc+0x50` |
| PCIe1 (5 GHz RTL8192DR, One) | `H_CFG 0x18B20000`, `H_EXT 0x18B21000`, `D_CFG0 0x18B30000`, `D_IO 0x18E00000` (2M), `D_MEM 0x1A000000` (16M) | — | PHY1 `sysc+0x54`, PERST via `CLK_MANAGE` bit 26 / GPIO `PEFGHDAT` bit 12 |

### 3.3 Interrupt Map (GIMR/GISR hwirq numbers)
- `hwirq 8`: Timer 0 (TC0)
- `hwirq 9`: Timer 1 (TC1)
- `hwirq 10`: **USB 2.0 Host (EHCI + OHCI)**
- `hwirq 11`: USB OTG
- `hwirq 12`: UART0 (`ttyS0`)
- `hwirq 13`: UART1
- `hwirq 15`: Ethernet / SwCore
- `hwirq 16 / 17`: GPIO ABCD / EFGH
- `hwirq 21 / 22`: PCIe0 / PCIe1 (note: verify `BSP_PCIE_IE` vs `BSP_PCIE_IP` bit 21/22 swap comment in `bspchip.h` during PCIe bring-up)

### 3.4 Flash, MTD Layout & Firmware Image Header
- **Bootloader:** Realtek `bootcode` at `0x00000000 - 0x0000FFFF` (64 KiB, includes config).
- **Verified prebuilt header** (`openwrt-realtek-rtl819xd-AP-fw-14042023.bin`):
  - Magic: `cs6c` (Realtek `cvimg` header, 16 bytes: magic `cs6c`, startAddr `0x80500000`, burnAddr `0x00010000`, len `big-endian u32`, trailing 2-byte checksum).
  - Load flow: Bootloader loads LZMA loader at `0x80500000`, which decompresses `vmlinux.bin.lzma` to `0x80000000` and jumps to `kernel_entry`.
  - Suggested 16 MiB SPI-NOR MTD partition layout in DTS:
    - `boot+cfg`: `0x00000000` size `0x00010000` (64 KiB, read-only)
    - `firmware`: `0x00010000` size `0x00FF0000` (~15.9 MiB, OpenWrt splitter -> `kernel` + `rootfs` + `rootfs_data`)

### 3.5 Mainline Linux 6.18 Wi-Fi Driver Status (`rtlwifi`)
Verified directly in Linux `v6.18` `drivers/net/wireless/realtek/rtlwifi/`:
- **RTL8192CE (2.4 GHz, N300 & One):** `CONFIG_RTL8192CE` (`rtl8192ce`) — supports `10ec:8176`, `10ec:8177`, `10ec:8178`, `10ec:8191`. Matches `rtl8192cd` PCI IDs (`8178`/`8176`).
- **RTL8192DR (5 GHz, Smart Box One):** `CONFIG_RTL8192DE` (`rtl8192de`) — supports `10ec:8193` and `10ec:002B`. Matches `rtl8192cd` PCI ID `10ec:8193`!
- **Big-Endian MIPS & AP-mode fixes:** Must port `dsl2750u-linux/kernel/patches/0002-rtlwifi-rtl8192ee-mips-be-and-ap-fixes.patch` (endianness fixes in `efuse.c`, `pci.c`, `core.c`) to `rtlwifi` so both `rtl8192ce` and `rtl8192de` work reliably in AP mode on big-endian RLX5281 with modern `hostapd` (802.11k/v/r).

### 3.6 Core First-Class Software Requirements (incl. USB Extroot)
- **Built into flash image (core):**
  - USB 2.0 Host: `kmod-usb-core`, `kmod-usb-ehci`, `kmod-usb-ohci`, `kmod-usb2`, `kmod-usb-storage`, `kmod-fs-ext4`, `block-mount`, `e2fsprogs`
  - Wi-Fi & Roaming: `kmod-rtl8192ce`, `kmod-rtl8192de`, `wpad-mbedtls` (full 802.11k/v/r), `iw`
  - VPN: `kmod-wireguard`, `wireguard-tools`
  - Web UI: `luci` (fits comfortably in 16 MiB flash!)
- **Installable as packages / on USB extroot:**
  - `usteer` (or `dawn`) for 802.11k/v/r roaming coordination
  - `zerotier` (compiled with our GCC 15 + musl Lexra toolchain — far cleaner than old GCC 4.6!)

---

## 4. Phase 1 & Phase 2 Roadmap

- **Phase 1 (Current):** Host deps, reference repos, hardware map, OpenWrt 25.12 + Linux 6.18 hybrid tree initialized at `openwrt-rtl8197d`, Lexra `lx5280` toolchain (binutils 2.45 + gcc 15 + musl 1.2.5) compiled & verified, initial `target/linux/rtl8197d` skeleton + DTS created.
- **Phase 2:** Adapt `c-lexra.c`/`tlb` for RLX5281 (32B cache lines, 64K/32K), wire up `rtl8197d.dtsi` + `beeline-smartbox-n300.dts` + `beeline-smartbox-one.dts` (including USB EHCI/OHCI + PHY init patch + dual PCIe), build first bootable initramfs/squashfs `cvimg` (`cs6c`) image for UART/TFTP testing.
- **Phase 3:** Verify UART boot, Ethernet/Switch, USB 2.0 extroot, PCIe0/PCIe1 + `rtl8192ce`/`rtl8192de` with `rtlwifi` BE fixes, `wpad-mbedtls` (802.11k/v/r), `usteer`, WireGuard, and ZeroTier packages.

---

## 5. Additional Confirmed User Requirements

- **802.11s Mesh Support:**
  - Verified in mainline Linux 6.18 \`drivers/net/wireless/realtek/rtlwifi/base.c\` and \`core.c\`: \`rtlwifi\` natively advertises \`BIT(NL80211_IFTYPE_MESH_POINT)\` and implements mesh point opmode handling for both \`rtl8192ce\` (2.4 GHz) and \`rtl8192de\` (5 GHz).
  - Enable \`CONFIG_MAC80211_MESH=y\` in kernel config and ship \`wpad-mesh-mbedtls\` (supports 802.11s mesh SAE + 802.11k/v/r roaming in one binary).
- **Existing Bootloader Compatibility:**
  - Keep 100% compatibility with the existing Realtek bootloader (\`cs6c\` / \`cvimg\` header at burn address \`0x00010000\`, load address \`0x80500000\`, kernel entry \`0x80000000\`) using \`webimg.py --build-cs6c\` and \`mtdsplit_cs6c.c\`. No bootloader replacement needed.

## 6. Phase 1 Completion Status

- **Toolchain:** \`staging_dir/toolchain-mips_lx5280_gcc-15.2.0_musl\` (Binutils 2.45.1 + GCC 15.2.0 + musl 1.2.5) compiled cleanly.
- **ISA Audit:** Both test ELF and \`musl libc.so\` verified to contain **zero** \`lwl\`/\`lwr\`/\`swl\`/\`swr\` instructions.
