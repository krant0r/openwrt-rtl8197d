// SPDX-License-Identifier: GPL-2.0
/*
 * User-mode MIPS-I unaligned (lwl/lwr/swl/swr) and MIPS32/r2 instruction
 * emulator for Realtek Lexra RLX5281 (RTL8197D / RTL8197DL).
 *
 * Invoked ONLY from do_ri() on Reserved Instruction traps in user mode:
 * zero overhead for natively compiled Lexra code.
 */

#include <linux/atomic.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/sched/signal.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <asm/ptrace.h>

static atomic_t emu_lwl  = ATOMIC_INIT(0);
static atomic_t emu_lwr  = ATOMIC_INIT(0);
static atomic_t emu_swl  = ATOMIC_INIT(0);
static atomic_t emu_swr  = ATOMIC_INIT(0);
static atomic_t emu_mul  = ATOMIC_INIT(0);
static atomic_t emu_clz  = ATOMIC_INIT(0);
static atomic_t emu_mov  = ATOMIC_INIT(0);
static atomic_t emu_bit  = ATOMIC_INIT(0);
static atomic_t emu_rot  = ATOMIC_INIT(0);
static atomic_t emu_pref = ATOMIC_INIT(0);
static atomic_t emu_trap = ATOMIC_INIT(0);

static inline void set_reg(struct pt_regs *regs, unsigned int reg, u32 val)
{
	if (reg != 0)
		regs->regs[reg] = (unsigned long)(s32)val;
}

static inline u32 get_reg(const struct pt_regs *regs, unsigned int reg)
{
	return reg ? (u32)regs->regs[reg] : 0;
}

/*
 * Big-endian MIPS-I LWL / LWR / SWL / SWR semantics:
 *   addr = regs[rs] + sign_extend(imm16), n = addr & 3 (0..3)
 *   LWL: loads (4 - n) bytes from [addr .. aligned_end] into MSB of rt
 *   LWR: loads (n + 1) bytes from [aligned_start .. addr] into LSB of rt
 *   SWL: stores (4 - n) MSBs of rt to [addr .. aligned_end]
 *   SWR: stores (n + 1) LSBs of rt to [aligned_start .. addr]
 */
static int emulate_lwl_be(struct pt_regs *regs, unsigned int rt, unsigned long addr)
{
	unsigned int n = addr & 3;
	unsigned int count = 4 - n;
	u32 val = get_reg(regs, rt);
	u8 b;
	unsigned int i;

	for (i = 0; i < count; i++) {
		unsigned int shift = 24 - (i * 8);
		if (get_user(b, (u8 __user *)(addr + i)))
			return SIGSEGV;
		val = (val & ~(0xffU << shift)) | ((u32)b << shift);
	}
	set_reg(regs, rt, val);
	atomic_inc(&emu_lwl);
	return 0;
}

static int emulate_lwr_be(struct pt_regs *regs, unsigned int rt, unsigned long addr)
{
	unsigned int n = addr & 3;
	unsigned int count = n + 1;
	unsigned long start = addr & ~3UL;
	u32 val = get_reg(regs, rt);
	u8 b;
	unsigned int i;

	for (i = 0; i < count; i++) {
		unsigned int shift = (count - 1 - i) * 8;
		if (get_user(b, (u8 __user *)(start + i)))
			return SIGSEGV;
		val = (val & ~(0xffU << shift)) | ((u32)b << shift);
	}
	set_reg(regs, rt, val);
	atomic_inc(&emu_lwr);
	return 0;
}

static int emulate_swl_be(struct pt_regs *regs, unsigned int rt, unsigned long addr)
{
	unsigned int n = addr & 3;
	unsigned int count = 4 - n;
	u32 val = get_reg(regs, rt);
	unsigned int i;

	for (i = 0; i < count; i++) {
		unsigned int shift = 24 - (i * 8);
		u8 b = (val >> shift) & 0xff;
		if (put_user(b, (u8 __user *)(addr + i)))
			return SIGSEGV;
	}
	atomic_inc(&emu_swl);
	return 0;
}

static int emulate_swr_be(struct pt_regs *regs, unsigned int rt, unsigned long addr)
{
	unsigned int n = addr & 3;
	unsigned int count = n + 1;
	unsigned long start = addr & ~3UL;
	u32 val = get_reg(regs, rt);
	unsigned int i;

	for (i = 0; i < count; i++) {
		unsigned int shift = (count - 1 - i) * 8;
		u8 b = (val >> shift) & 0xff;
		if (put_user(b, (u8 __user *)(start + i)))
			return SIGSEGV;
	}
	atomic_inc(&emu_swr);
	return 0;
}

int simulate_lexra(struct pt_regs *regs, unsigned int opcode)
{
	unsigned int op   = (opcode >> 26) & 0x3f;
	unsigned int rs   = (opcode >> 21) & 0x1f;
	unsigned int rt   = (opcode >> 16) & 0x1f;
	unsigned int rd   = (opcode >> 11) & 0x1f;
	unsigned int sa   = (opcode >> 6)  & 0x1f;
	unsigned int func = opcode & 0x3f;
	s16 imm           = (s16)(opcode & 0xffff);
	u32 vrs           = get_reg(regs, rs);
	u32 vrt           = get_reg(regs, rt);

	switch (op) {
	case 0x22: /* LWL */
		return emulate_lwl_be(regs, rt, (unsigned long)(vrs + (s32)imm));
	case 0x26: /* LWR */
		return emulate_lwr_be(regs, rt, (unsigned long)(vrs + (s32)imm));
	case 0x2a: /* SWL */
		return emulate_swl_be(regs, rt, (unsigned long)(vrs + (s32)imm));
	case 0x2e: /* SWR */
		return emulate_swr_be(regs, rt, (unsigned long)(vrs + (s32)imm));
	case 0x33: /* PREF -> NOP */
		atomic_inc(&emu_pref);
		return 0;

	case 0x00: /* SPECIAL */
		switch (func) {
		case 0x02: /* ROTR (rs == 1) */
			if (rs == 1) {
				u32 r = sa ? ((vrt >> sa) | (vrt << (32 - sa))) : vrt;
				set_reg(regs, rd, r);
				atomic_inc(&emu_rot);
				return 0;
			}
			break;
		case 0x06: /* ROTRV (sa == 1) */
			if (sa == 1) {
				unsigned int s = vrs & 31;
				u32 r = s ? ((vrt >> s) | (vrt << (32 - s))) : vrt;
				set_reg(regs, rd, r);
				atomic_inc(&emu_rot);
				return 0;
			}
			break;
		case 0x0a: /* MOVZ */
			if (vrt == 0)
				set_reg(regs, rd, vrs);
			atomic_inc(&emu_mov);
			return 0;
		case 0x0b: /* MOVN */
			if (vrt != 0)
				set_reg(regs, rd, vrs);
			atomic_inc(&emu_mov);
			return 0;
		case 0x30: /* TGE */
			atomic_inc(&emu_trap);
			return ((s32)vrs >= (s32)vrt) ? SIGTRAP : 0;
		case 0x31: /* TGEU */
			atomic_inc(&emu_trap);
			return (vrs >= vrt) ? SIGTRAP : 0;
		case 0x32: /* TLT */
			atomic_inc(&emu_trap);
			return ((s32)vrs < (s32)vrt) ? SIGTRAP : 0;
		case 0x33: /* TLTU */
			atomic_inc(&emu_trap);
			return (vrs < vrt) ? SIGTRAP : 0;
		case 0x34: /* TEQ */
			atomic_inc(&emu_trap);
			return (vrs == vrt) ? SIGFPE : 0;
		case 0x36: /* TNE */
			atomic_inc(&emu_trap);
			return (vrs != vrt) ? SIGTRAP : 0;
		}
		break;

	case 0x1c: /* SPECIAL2 */
		switch (func) {
		case 0x00: { /* MADD */
			s64 acc = ((s64)(s32)regs->hi << 32) | (u32)regs->lo;
			acc += (s64)(s32)vrs * (s64)(s32)vrt;
			regs->hi = (unsigned long)(s32)(acc >> 32);
			regs->lo = (unsigned long)(s32)(u32)acc;
			atomic_inc(&emu_mul);
			return 0;
		}
		case 0x01: { /* MADDU */
			u64 acc = ((u64)(u32)regs->hi << 32) | (u32)regs->lo;
			acc += (u64)vrs * (u64)vrt;
			regs->hi = (unsigned long)(s32)(u32)(acc >> 32);
			regs->lo = (unsigned long)(s32)(u32)acc;
			atomic_inc(&emu_mul);
			return 0;
		}
		case 0x02: /* MUL */
			set_reg(regs, rd, (u32)((s32)vrs * (s32)vrt));
			atomic_inc(&emu_mul);
			return 0;
		case 0x04: { /* MSUB */
			s64 acc = ((s64)(s32)regs->hi << 32) | (u32)regs->lo;
			acc -= (s64)(s32)vrs * (s64)(s32)vrt;
			regs->hi = (unsigned long)(s32)(acc >> 32);
			regs->lo = (unsigned long)(s32)(u32)acc;
			atomic_inc(&emu_mul);
			return 0;
		}
		case 0x05: { /* MSUBU */
			u64 acc = ((u64)(u32)regs->hi << 32) | (u32)regs->lo;
			acc -= (u64)vrs * (u64)vrt;
			regs->hi = (unsigned long)(s32)(u32)(acc >> 32);
			regs->lo = (unsigned long)(s32)(u32)acc;
			atomic_inc(&emu_mul);
			return 0;
		}
		case 0x20: /* CLZ */
			set_reg(regs, rd, vrs ? __builtin_clz(vrs) : 32);
			atomic_inc(&emu_clz);
			return 0;
		case 0x21: /* CLO */
			set_reg(regs, rd, ~vrs ? __builtin_clz(~vrs) : 32);
			atomic_inc(&emu_clz);
			return 0;
		}
		break;

	case 0x1f: /* SPECIAL3 */
		switch (func) {
		case 0x00: { /* EXT */
			unsigned int pos = sa;
			unsigned int size = rd + 1;
			u32 mask = (size >= 32) ? ~0U : ((1U << size) - 1U);
			set_reg(regs, rt, (vrs >> pos) & mask);
			atomic_inc(&emu_bit);
			return 0;
		}
		case 0x04: { /* INS */
			unsigned int pos = sa;
			unsigned int msb = rd;
			if (msb >= pos) {
				unsigned int size = msb - pos + 1;
				u32 mask = (size >= 32) ? ~0U : ((1U << size) - 1U);
				u32 res = (vrt & ~(mask << pos)) | ((vrs & mask) << pos);
				set_reg(regs, rt, res);
				atomic_inc(&emu_bit);
				return 0;
			}
			break;
		}
		case 0x20: /* BSHFL */
			switch (sa) {
			case 0x02: { /* WSBH */
				u32 res = ((vrt & 0x00ff00ffU) << 8) |
					  ((vrt & 0xff00ff00U) >> 8);
				set_reg(regs, rd, res);
				atomic_inc(&emu_bit);
				return 0;
			}
			case 0x10: /* SEB */
				set_reg(regs, rd, (u32)(s32)(s8)vrt);
				atomic_inc(&emu_bit);
				return 0;
			case 0x18: /* SEH */
				set_reg(regs, rd, (u32)(s32)(s16)vrt);
				atomic_inc(&emu_bit);
				return 0;
			}
			break;
		}
		break;
	}

	return -1;
}

#ifdef CONFIG_PROC_FS
static int lexra_emu_proc_show(struct seq_file *m, void *v)
{
	seq_printf(m, "lwl:  %d\n", atomic_read(&emu_lwl));
	seq_printf(m, "lwr:  %d\n", atomic_read(&emu_lwr));
	seq_printf(m, "swl:  %d\n", atomic_read(&emu_swl));
	seq_printf(m, "swr:  %d\n", atomic_read(&emu_swr));
	seq_printf(m, "mul:  %d\n", atomic_read(&emu_mul));
	seq_printf(m, "clz:  %d\n", atomic_read(&emu_clz));
	seq_printf(m, "mov:  %d\n", atomic_read(&emu_mov));
	seq_printf(m, "bit:  %d\n", atomic_read(&emu_bit));
	seq_printf(m, "rot:  %d\n", atomic_read(&emu_rot));
	seq_printf(m, "pref: %d\n", atomic_read(&emu_pref));
	seq_printf(m, "trap: %d\n", atomic_read(&emu_trap));
	return 0;
}

static int __init lexra_emu_proc_init(void)
{
	proc_create_single("lexra_emu", 0444, NULL, lexra_emu_proc_show);
	return 0;
}
late_initcall(lexra_emu_proc_init);
#endif
