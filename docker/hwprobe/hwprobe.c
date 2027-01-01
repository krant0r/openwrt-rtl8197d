// SPDX-License-Identifier: GPL-2.0
/* Probe and benchmark of the crypto block at 0x1800c000. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/io.h>
#include <crypto/aes.h>

static int stage;
module_param(stage, int, 0);
static int dll;
module_param(dll, int, 0);

#define R(a) (*(volatile u32 *)(0xb8000000UL + (a)))
#define CLK 0x10
#define DLL 0x38
#define SDAR 0xc000
#define DDAR 0xc004
#define CSR 0xc008
#define CTR 0xc00c
#define DONE 0xf800
#define NS 3

static struct platform_device *pd;
static volatile u32 *sd, *dd;
static dma_addr_t sdp, ddp, kp, bp;
static u8 *k, *b;

static const u8 key[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
static const u8 pt[16] = {0x6b,0xc1,0xbe,0xe2,0x2e,0x40,0x9f,0x96,0xe9,0x3d,0x7e,0x11,0x73,0x93,0x17,0x2a};
static const u8 ct[16] = {0x76,0x49,0xab,0xac,0x81,0x19,0xb2,0x46,0xce,0xe9,0x8e,0x9b,0x12,0xe9,0x19,0x7d};

static int run(u32 len, int ctr)
{
	int i;
	u32 mode = ctr ? BIT(18) : BIT(19);

	/* destination first */
	dd[1] = bp; dd[2] = 0;
	dd[0] = BIT(31) | BIT(30) | len;
	sd[8] = BIT(31) | BIT(30) | len; sd[9] = 0; sd[10] = 0; sd[11] = bp;
	sd[4] = BIT(31) | 16; sd[5] = 0; sd[6] = 0; sd[7] = kp + 16;
	sd[1] = len; sd[2] = 0; sd[3] = kp;
	/* own, fs, kam=7 (encrypt), aeskl=1 (128 bit) */
	sd[0] = BIT(31) | BIT(29) | (7 << 23) | (1 << 21) | mode | 16;
	wmb();
	R(CSR) = R(CSR) | DONE;
	R(CSR) = R(CSR) | 2;
	for (i = 0; i < 20000; i++) {
		if (R(CSR) & DONE)
			break;
		udelay(1);
	}
	return (R(CSR) & DONE) == 0x1000 ? 0 : -EIO;
}

static int __init hwprobe_init(void)
{
	struct crypto_aes_ctx *ctx;
	u32 clk = R(CLK), d = R(DLL);
	static const u32 sizes[] = { 64, 1024, 16368 };
	ktime_t t;
	int i, j, n, r, ctr;
	s64 us;
	u8 iv[16];

	pr_info("hwprobe: CLK %08x DLL %08x\n", clk, d);
	if (stage < 1)
		return -ENODEV;
	if (dll)
		R(DLL) = d | BIT(23);
	R(CLK) = clk | BIT(17);
	mdelay(1);
	pr_info("hwprobe: CLK now %08x\n", R(CLK));
	pr_info("hwprobe: regs %08x %08x %08x %08x\n", R(SDAR), R(DDAR), R(CSR), R(CTR));
	/* reads only: does any clock bit make the block visible? */
	for (i = 9; i < 32; i++) {
		if (clk & BIT(i))
			continue;
		R(CLK) = clk | BIT(17) | BIT(i);
		udelay(200);
		pr_info("hwprobe: clock bit %d: %08x %08x %08x %08x\n", i,
			R(SDAR), R(DDAR), R(CSR), R(CTR));
		R(CLK) = clk | BIT(17);
	}
	if (stage < 2)
		goto out;

	/* no DMA here: do the registers keep a value? */
	R(SDAR) = 0x00123440;
	R(DDAR) = 0x00567880;
	R(CTR) = BIT(6) | (1 << 3) | 1;
	pr_info("hwprobe: written 00123440 00567880 .. 00000049, read %08x %08x %08x %08x\n",
		R(SDAR), R(DDAR), R(CSR), R(CTR));
	R(CTR) = 0;
	R(SDAR) = 0;
	R(DDAR) = 0;
	if (stage < 3)
		goto out;

	pd = platform_device_register_simple("hwprobe", -1, NULL, 0);
	if (IS_ERR(pd))
		goto out;
	dma_coerce_mask_and_coherent(&pd->dev, DMA_BIT_MASK(32));
	sd = dma_alloc_coherent(&pd->dev, 256, &sdp, GFP_KERNEL);
	dd = dma_alloc_coherent(&pd->dev, 256, &ddp, GFP_KERNEL);
	k = dma_alloc_coherent(&pd->dev, 64, &kp, GFP_KERNEL);
	b = dma_alloc_coherent(&pd->dev, 16384, &bp, GFP_KERNEL);
	if (!sd || !dd || !k || !b)
		goto out2;
	memset((void *)sd, 0, 256);
	memset((void *)dd, 0, 256);
	R(CSR) = R(CSR) | 1;
	mdelay(1);
	R(SDAR) = sdp;
	R(DDAR) = ddp;
	R(CTR) = BIT(6) | (2 << 3) | 2;
	memcpy(k, key, 16);
	for (i = 0; i < 16; i++)
		k[16 + i] = i;
	memcpy(b, pt, 16);
	r = run(16, 0);
	pr_info("hwprobe: CBC r=%d CSR %08x dst %08x out %16phN %s\n", r, R(CSR), dd[0], b,
		memcmp(b, ct, 16) ? "WRONG" : "CORRECT");
	if (r || memcmp(b, ct, 16))
		goto out2;

	for (ctr = 0; ctr < 2; ctr++)
		for (i = 0; i < ARRAY_SIZE(sizes); i++) {
			n = max(20, (int)(2000000 / sizes[i] / 4));
			t = ktime_get();
			for (j = 0, r = 0; j < n && !r; j++)
				r = run(sizes[i], ctr);
			us = ktime_us_delta(ktime_get(), t);
			pr_info("hwprobe: HW %s %u bytes x%d r=%d %lld us = %llu kB/s\n",
				ctr ? "CTR" : "CBC", sizes[i], j, r, us,
				div64_u64((u64)j * sizes[i] * 1000, us ?: 1));
		}
	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (ctx) {
		u8 *c = kzalloc(16384, GFP_KERNEL);

		aes_expandkey(ctx, key, 16);
		memset(iv, 0, 16);
		t = ktime_get();
		for (j = 0; c && j < 20; j++)
			for (i = 0; i < 16368; i += 16) {
				for (n = 0; n < 4; n++)
					((u32 *)iv)[n] ^= ((u32 *)(c + i))[n];
				aes_encrypt(ctx, iv, iv);
				memcpy(c + i, iv, 16);
			}
		us = ktime_us_delta(ktime_get(), t);
		pr_info("hwprobe: CPU CBC %lld us = %llu kB/s\n", us,
			div64_u64(20ULL * 16368 * 1000, us ?: 1));
		kfree(c);
		kfree(ctx);
	}
out2:
	R(CSR) = R(CSR) | 1;
	mdelay(1);
	if (b) dma_free_coherent(&pd->dev, 16384, b, bp);
	if (k) dma_free_coherent(&pd->dev, 64, k, kp);
	if (dd) dma_free_coherent(&pd->dev, 256, (void *)dd, ddp);
	if (sd) dma_free_coherent(&pd->dev, 256, (void *)sd, sdp);
	platform_device_unregister(pd);
out:
	R(CLK) = clk;
	R(DLL) = d;
	return -ENODEV;
}
module_init(hwprobe_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("crypto block test");
