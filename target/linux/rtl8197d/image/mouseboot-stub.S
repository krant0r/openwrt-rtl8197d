/* SPDX-License-Identifier: GPL-2.0-only
 *
 * First code of the MouseBOOT image, started at 0x80600000. MouseBOOT has loaded
 * the whole image to RAM. Join the two parts of the kernel at the address it is
 * linked for and start it. mkmouseboot.py fills in the table at 0x100.
 * a0-a3 stay as they are. MIPS I: one nop after every load.
 */
	.set	noreorder
	.set	noat
	.text
	.globl	_start
_start:
	lui	$t0, 0x8060
	ori	$t0, $t0, 0x100
	lw	$t1, 0($t0)		/* source, destination, length of part 1 */
	lw	$t2, 4($t0)
	lw	$t3, 8($t0)
	bal	copy
	nop
	lw	$t1, 12($t0)		/* the same for part 2 */
	lw	$t2, 16($t0)
	lw	$t3, 20($t0)
	bal	copy
	nop
	lw	$t9, 24($t0)		/* entry of the kernel */

	/* Write back the D-cache, invalidate the I-cache, on a 0 -> 1 edge of CCTL */
	mtc0	$zero, $20
	nop
	nop
	nop
	li	$t4, 0x202
	mtc0	$t4, $20
	nop
	nop
	nop
	mtc0	$zero, $20
	nop
	nop
	nop
	jr	$t9
	nop

copy:	/* whole words, upwards */
	addu	$t3, $t1, $t3
1:	lw	$t4, 0($t1)
	addiu	$t1, $t1, 4
	sw	$t4, 0($t2)
	bne	$t1, $t3, 1b
	addiu	$t2, $t2, 4
	jr	$ra
	nop
