/* SPDX-License-Identifier: GPL-2.0 */
#ifndef RTL8196E_REGS_H
#define RTL8196E_REGS_H

#include <linux/types.h>

/*
 * Minimal register map for RTL8196E.
 * Keep this file small and only add what the new driver uses.
 */

#define RTL8196E_UNCACHE_MASK 0x20000000

static inline void *rtl8196e_uncached_addr(void *p)
{
	return (void *)((unsigned long)p | RTL8196E_UNCACHE_MASK);
}

/*
 * MMIO helpers for Ethernet registers accessed via compile-time KSEG1
 * constants. Deliberately NOT routed through an ioremap()ed pointer
 * (ETH-S01 decision): on MIPS, ioremap of these low-512MB physical
 * windows returns the very same KSEG1 alias, so pointer routing would
 * only replace a foldable lui+lw/sw pair with an unfoldable dependent
 * load in the hot paths (ISR, kick, NAPI) -- the class of "obvious"
 * change this platform has benched and rejected before (F11/F13/F15).
 * The constants are an *enforced* invariant, not an assumption: probe
 * claims the three DT reg windows and fails if any ioremap result
 * differs from these bases (see rtl8196e_probe).
 */
static inline void rtl8196e_writel(u32 val, u32 reg)
{
	*(volatile u32 *)(reg) = val;
}

static inline u32 rtl8196e_readl(u32 reg)
{
	return *(volatile u32 *)(reg);
}

/* Base addresses */
#define SYSTEM_BASE    0xB8000000
#define SWCORE_BASE    0xBB800000
#define ASIC_TABLE_BASE 0xBB000000

#define SYS_CLK_MAG   (SYSTEM_BASE + 0x0010)
#define CM_ACTIVE_SWCORE (1 << 11)
#define CM_PROTECT (1 << 27)

#define CPU_IFACE_BASE (SYSTEM_BASE + 0x10000)
/* MAC / PHY control */
#define SWMACCR_BASE (SWCORE_BASE + 0x4000)
#define PCRAM_BASE   (SWCORE_BASE + 0x4100)
#define ALE_BASE     (0x4400 + SWCORE_BASE)

/* CPU interface registers */
#define CPUICR    (0x000 + CPU_IFACE_BASE)
#define CPURPDCR0 (0x004 + CPU_IFACE_BASE)
#define CPURPDCR1 (0x008 + CPU_IFACE_BASE)
#define CPURPDCR2 (0x00C + CPU_IFACE_BASE)
#define CPURPDCR3 (0x010 + CPU_IFACE_BASE)
#define CPURPDCR4 (0x014 + CPU_IFACE_BASE)
#define CPURPDCR5 (0x018 + CPU_IFACE_BASE)
#define CPURMDCR0 (0x01C + CPU_IFACE_BASE)
#define CPUTPDCR0 (0x020 + CPU_IFACE_BASE)
#define CPUQDM0   (0x030 + CPU_IFACE_BASE)
#define CPUQDM2   (0x034 + CPU_IFACE_BASE)
#define CPUQDM4   (0x038 + CPU_IFACE_BASE)
#define CPUIIMR   (0x028 + CPU_IFACE_BASE)
#define CPUIISR   (0x02C + CPU_IFACE_BASE)

/* Switch misc */
#define SWMISC_BASE (0x4200 + SWCORE_BASE)
#define SSIR       (0x04 + SWMISC_BASE)
#define SIRR       (SSIR)
#define TRXRDY     (1 << 0)
#define MEMCR      (0x34 + SWMISC_BASE)

/*
 * Switch-core descriptor diagnostics (vendor SDK V3.4.7.3
 * rtl865xc_asicregs.h, real values): SWCORECNR = SWCORE_BASE + 0x6000;
 * DESCDIAG_BASE = SWCORECNR + 0x100. Per-port descriptor counters follow,
 * port 6 = CPU port. Read-only; used by the panic/recovery
 * fingerprint as a switch-side view of CPU-port descriptor progress to
 * cross-check against the driver's rx_idx (switch-vs-driver desync).
 */
#define SWCORECNR     (SWCORE_BASE + 0x6000)
#define DESCDIAG_BASE (SWCORECNR + 0x100)
#define P6_DCR0       (DESCDIAG_BASE + 0x070)  /* Port CPU Descriptor Counter Register 0 */

/* LED controller (switch ASIC) */
#define LEDCREG        (0x0100 + SWMISC_BASE)  /* 0xBB804300 */
#define LEDMODE_DIRECT (2 << 20)               /* Bits 21:20 = 10: direct mode */
#define DIRECTLCR      (0x0114 + SWMISC_BASE)  /* 0xBB804314 */
#define DIRECTLCR_DEFAULT 0x1003FFFF           /* Reset value (LEDs on) */

/* VLAN / netif mapping */
#define VCR0      (0x00 + 0x4A00 + SWCORE_BASE)
#define PVCR0      (0x08 + 0x4A00 + SWCORE_BASE)
#define PLITIMR    (0x20 + ALE_BASE)

#define EN_ALL_PORT_VLAN_INGRESS_FILTER (0x1ff << 0)
#define EN_1QTAGVIDIGNORE (1U << 31) /* classify tagged frames by PVID */

/* Output queue control */
#define OQNCR_BASE (SWCORE_BASE + 0x4700)
#define QNUMCR    (0x54 + OQNCR_BASE)

/* PHY/MAC registers */
#define PCRP0     (0x004 + PCRAM_BASE)
#define PSRP0     (0x028 + PCRAM_BASE)
#define MDCIOCR   (0x004 + SWMACCR_BASE)
#define MDCIOSR   (0x008 + SWMACCR_BASE)

/* PHY bits */
#define EnablePHYIf        (1 << 0)
#define MacSwReset         (1 << 3)
/*
 * PCR AcptMaxLen field (bits [2:1] per the RTL865xB layout): switch-side
 * ingress accept-max-length. Reference only — the driver does NOT program it.
 * The vendor SDK never writes this field, its bit position is chip-variant
 * dependent, and the silicon reset default (1536) already keeps an accepted
 * frame below RTL8196E_CLUSTER_SIZE (1700). Left here to document the field,
 * not to be written on RTL8196E without empirical bit-position validation.
 */
#define AcptMaxLen_MASK    (3 << 1)
#define AcptMaxLen_1536    (0 << 1)
#define AcptMaxLen_1552    (1 << 1)
#define AcptMaxLen_9K      (2 << 1)
#define AcptMaxLen_16K     (3 << 1)
#define PCRP6              (0x01C + PCRAM_BASE)

/* MACCR & System/Port Based Flow Control Threshold Registers (RTL865xC/8197D) */
#define MACCR              (0x000 + SWMACCR_BASE)
#define CF_RXIPG_MASK      (0xf << 0)
#define CF_FCDSC_OFFSET    4
#define CF_FCDSC_MASK      (0x7f << 4)
#define SELIPG_MASK        (0x3 << 18)
#define SELIPG_11          (2 << 18)

#define SBFCTR             (SWCORE_BASE + 0x4500)
#define SBFCR0             (0x000 + SBFCTR)
#define SBFCR1             (0x004 + SBFCTR)
#define SBFCR2             (0x008 + SBFCTR)
#define PBFCR0             (0x00C + SBFCTR)
#define PBFCR6             (0x024 + SBFCTR)
#define PSCR               (SWCORE_BASE + 0x4800)
#define ELBPCR             (0x104 + PSCR)
#define ELBTTCR            (0x108 + PSCR)
#define PortStatusLinkUp   (1 << 4)
#define PortStatusDuplex   (1 << 3)
#define PortStatusLinkSpeed_MASK (3 << 0)
#define PortStatusLinkSpeed_OFFSET 0
#define STP_PortST_MASK (3 << 4)
#define STP_PortST_FORWARDING (3 << 4)

/* MDIO */
#define COMMAND_READ  (0 << 31)
#define COMMAND_WRITE (1 << 31)
#define PHYADD_OFFSET 24
#define REGADD_OFFSET 16
#define MDC_STATUS    (1 << 31)

/* ALE / L2 / L3 / L4 control */
#define TEACR    (0x00 + ALE_BASE)
#define TEATCR   (0x04 + ALE_BASE)
#define ALECR    (0x0C + ALE_BASE)
#define MSCR     (0x10 + ALE_BASE)
/*
 * NAPT ageing value (6 bits), used both for the per-protocol reload values in
 * TEATCR and for new table entries. The scale is not linear, see
 * rtl_napt_age_to_sec(): 0x0f is about 61 s, 0x20 is 22 min, 0x3f is 3 days.
 */
#define NAPT_AGE_RELOAD  0x0fU
#define L4AgingDisable (1 << 1)
#define TTL_1Enable    (1 << 16)
#define SWTCR0   (0x18 + ALE_BASE)
#define SWTCR1   (0x1c + ALE_BASE)
#define FFCR     (0x28 + ALE_BASE)
#define CSCR     (0x048 + SWMACCR_BASE)
#define SWTCR0_TLU_START (1 << 18)
#define SWTCR0_TLU_BUSY  (1 << 19)
#define EN_L2    (1 << 0)
#define EN_L3    (1 << 1)
#define EN_L4    (1 << 2)

#define TLU_CTRL        (SWCORE_BASE + 0x4418)
#define TLU_CTRL_START  (1 << 18)
#define TLU_CTRL_READY  (1 << 19)
#define LIMDBC_MASK (3 << 16)
#define LIMDBC_VLAN (0 << 16)
#define NAPTF2CPU (1 << 14)
#define EnNAPTAutoDelete    (1 << 2)
#define EnNAPTAutoLearn     (1 << 1)
#define EnNAPTRNotFoundDrop (1 << 0)	/* 1: drop on reverse NAPT miss, 0: to CPU */
#define EN_UNUNICAST_TOCPU (1 << 1)
#define EN_UNMCAST_TOCPU (1 << 0)
#define EN_MCAST (1 << 3)
#define MultiPortModeP_OFFSET 5
#define MultiPortModeP_MASK (0x1ff)
#define MCAST_PORT_EXT_MODE_OFFSET MultiPortModeP_OFFSET
#define MCAST_PORT_EXT_MODE_MASK MultiPortModeP_MASK
/*
 * CSCR (Checksum Control Register) bit layout per Realtek SDK V3.4.7.3
 * (`rtl819x/linux-2.6.30/include/asm-rlx/rtl865x/rtl865xc_asicregs.h:1098`).
 *
 * RTL8196E layout:
 *   bit 0 — L2CRCErrAllow      (port-to-port L2 CRC error allow)
 *   bit 1 — L3ChkSErrAllow     (port-to-port L3 csum error allow)
 *   bit 2 — L4ChkSErrAllow     (port-to-port L4 csum error allow)
 *   bit 3 — AcceptL2Err        (CPU port L2 CRC error allow, default 1) [RTL_8196C/8198/819XD/8196E]
 *   bit 4 — EnL3ChkCal         (enable L3 csum recalculation on forward)
 *   bit 5 — EnL4ChkCal         (enable L4 csum recalculation on forward)
 *
 * Note: ALLOW_L3/L4_CHKSUM_ERR (bits 1-2) gate port-to-port forwarding,
 * NOT the trap-to-CPU path — confirmed empirically (driver audit
 * follow-up bench): clearing these bits does not stop bad-csum frames
 * from reaching the CPU rx ring. The CPU-port-side equivalent for L3/L4
 * does not exist; only AcceptL2Err is exposed at bit 3 and only for L2.
 *
 * The legacy SDK (`rtl819x/...AsicDriver/rtl865x_asicL2.c:309-315`) ships
 * incorrect bit positions for this chip family — its EN_ETHER_L3/L4_REC
 * defines (bits 3-4) collide with AcceptL2Err and miss the real EnL3/L4
 * recalculation bits at 4-5. We do not enable the recalc bits at all in
 * this driver; if a future change needs them, use the SDK V3.4.7.3
 * positions above, not the legacy ones.
 */
#define L2CRCErrAllow       (1 << 0)
#define L3ChkSErrAllow      (1 << 1)
#define L4ChkSErrAllow      (1 << 2)
#define AcceptL2Err         (1 << 3)
#define EnL3ChkCal          (1 << 4)
#define EnL4ChkCal          (1 << 5)
/*
 * Compatibility aliases for the names used by rtl8196e_hw.c's CSCR clear
 * (kept stable in 6.18 to avoid touching the hot init path while
 * documenting the underlying truth in the names above).
 */
#define ALLOW_L2_CHKSUM_ERR L2CRCErrAllow
#define ALLOW_L3_CHKSUM_ERR L3ChkSErrAllow
#define ALLOW_L4_CHKSUM_ERR L4ChkSErrAllow

/* ALECR bits */
#define EN_PPPOE            (1 << 18)	/* add and remove the PPPoE header when routing */

/* TEACR bits */
#define PPPoEAgingDisable   (1 << 2)

/* SWTCR1 bits */
#define EnL4WayH      (1 << 9)
#define ENNATT2LOG    (1 << 10)
#define ENFRAGTOACLPT (1 << 11)
#define EnNAP8651B    (1 << 12)	/* NAPT takes the next hop from EXT_INT_IP, not from the route */
#define L4EnHash1     (1 << 13)

/* NETIF word1 routing enable bit */
#define NETIF_EN_HW_ROUTE (1U << 29)

/* ASIC table types */
#define RTL8196E_TBL_L2       0
#define RTL8196E_TBL_ARP      1
#define RTL8196E_TBL_L3_ROUTE 2
#define RTL8196E_TBL_NETIF    4
#define RTL8196E_TBL_EXT_IP   5
#define RTL8196E_TBL_VLAN     6
#define RTL8196E_TBL_L4_NAPT  9
#define RTL8196E_TBL_PPPOE    11
#define RTL8196E_TBL_NEXTHOP  13

#define RTL8196E_NETIF_TABLE_SIZE 8
#define RTL8196E_VLAN_TABLE_SIZE 16
#define RTL8196E_CPU_PORT_MASK  0x20
#define RTL8196E_NUM_PHY_PORTS  5	/* ports 0-4 have an embedded PHY */

/* ASIC table access */
#define TBL_ACCESS_BASE (SWCORE_BASE + 0x4d00)
#define TBL_ACCESS_CTRL (TBL_ACCESS_BASE + 0x00)
#define TBL_ACCESS_STAT (TBL_ACCESS_BASE + 0x04)
#define TBL_ACCESS_ADDR (TBL_ACCESS_BASE + 0x08)
#define TBL_ACCESS_DATA (TBL_ACCESS_BASE + 0x20)
#define TBL_ACCESS_BUSY (1 << 0)
#define TBL_ACCESS_CMD_WRITE 9

/* CPUICR bits */
#define TXCMD            (1 << 31)
#define RXCMD            (1 << 30)
#define BUSBURST_32WORDS 0
#define BUSBURST_64WORDS (1 << 28)
#define BUSBURST_128WORDS (2 << 28)
#define MBUF_2048BYTES   (4 << 24)
#define EXCLUDE_CRC      (1 << 16)
#define TXFD             (1 << 23)

/* Interrupt bits */
#define LINK_CHANGE_IE         (1 << 31)
#define PKTHDR_DESC_RUNOUT_IE_ALL (0x3f << 17)
#define RX_DONE_IE_ALL         (0x3f << 3)

#define LINK_CHANGE_IP         (1 << 31)
#define PKTHDR_DESC_RUNOUT_IP_ALL (0x3f << 17)
#define MBUF_DESC_RUNOUT_IP_ALL   (1 << 16)
#define RX_DONE_IP_ALL         (0x3f << 3)

/* Reset bits */
#define FULL_RST               (1 << 2)

#endif /* RTL8196E_REGS_H */
