// SPDX-License-Identifier: GPL-2.0
/*
 * PCIe host controller for Realtek RTL819x SoCs (RTL8196E / RTL8197D).
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_pci.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/sysfs.h>

#define DRV_NAME "rtl819x-pcie"

/* The vendor kernel also runs the whole start sequence twice before giving up */
#define RTL819X_LINK_TRIES		2

/* System controller registers */
#define RTL819X_SYSC_CLK_MANAGE		0x0010
#define  RTL819X_ACTIVE_PCIE0		BIT(14)
#define  RTL819X_ACTIVE_PCIE1		BIT(16)
#define  RTL819X_8197D_CLK_BITS		0x001d3000 /* BIT(12,13,16,18,19,20) */
#define  RTL819X_8196E_CLK_BITS		(BIT(12) | BIT(13) | BIT(18))
#define  RTL819X_PERST			BIT(26)
#define RTL819X_SYSC_PIN_MUX		0x0040
#define RTL819X_SYSC_PCIE0_PHY		0x0050
#define RTL819X_SYSC_PCIE1_PHY		0x0054
#define  RTL819X_MDIO_BIT3		BIT(3)
#define  RTL819X_MDIO_RST		BIT(0)
#define  RTL819X_MDIO_LOAD_DONE		BIT(1)

/* RTL8197D GPIO port A..D base for PCIe1 PERST (GPIOA2) */
#define RTL8197D_GPIO_BASE		0x18003500
#define RTL8197D_GPIO_PABCDCNR		0x00
#define RTL8197D_GPIO_PABCDDIR		0x08
#define RTL8197D_GPIO_PABCDDAT		0x0c
#define RTL8197D_PCIE1_PERST_BIT	BIT(2)

/* PCIe block, "RC extended" register window. */
#define RTL819X_MDIO_CMD		0x0000	/* write-triggered */
#define  RTL819X_MDIO_REG_SHIFT		8
#define  RTL819X_MDIO_DATA_SHIFT	16
#define  RTL819X_MDIO_WRITE		BIT(0)
#define RTL819X_PHY_PWRCR		0x0008
#define  RTL819X_PHY_LTSSM_EN		BIT(0)
#define  RTL819X_PHY_RESET_N		BIT(7)

/* Root-complex config space; LTSSM state lives above the standard header. */
#define RTL819X_RC_LTSSM		0x0728
#define  RTL819X_LTSSM_STATE		GENMASK(4, 0)
#define  RTL819X_LTSSM_L0		0x11

/* The standard config header, as the PCI core has set it up */
#define RTL819X_HDR_DWORDS		16

struct rtl819x_pcie {
	struct device *dev;
	void __iomem *rc_cfg;		/* root complex config space  */
	void __iomem *dev_cfg;		/* downstream device config   */
	void __iomem *phy;		/* PHY + MDIO command window  */
	struct regmap *sysc;
	u8 rc_bus;
	u32 port;
	bool refclk_25mhz;
	bool is_8197d;
	struct mutex reset_lock;
	struct pci_dev *root;
	struct pci_dev *endpoint;
	u32 root_hdr[RTL819X_HDR_DWORDS];
	u32 endpoint_hdr[RTL819X_HDR_DWORDS];
};

struct rtl819x_phy_reg {
	u8 reg;
	u16 val;
};

/* PHY initialisation table, 40 MHz reference clock (RTL8196E). */
static const struct rtl819x_phy_reg rtl819x_phy_init_40mhz[] = {
	{ 0x00, 0xd087 }, { 0x01, 0x0003 }, { 0x02, 0x4d18 }, { 0x05, 0x0bcb },
	{ 0x06, 0xf148 }, { 0x07, 0x31ff }, { 0x08, 0x18d5 }, { 0x09, 0x539c },
	{ 0x0a, 0x20eb }, { 0x0d, 0x1766 }, { 0x0b, 0x0711 }, { 0x0f, 0x0a00 },
	{ 0x19, 0xfce0 }, { 0x1a, 0x7e4f }, { 0x1b, 0xfc01 }, { 0x1e, 0xc280 },
};

/* PHY initialisation table, 25 MHz reference clock (RTL8197D Smart Box One). */
static const struct rtl819x_phy_reg rtl8197d_phy_init_25mhz[] = {
	{ 0x00, 0xd087 }, { 0x01, 0x0003 }, { 0x02, 0x4d19 }, { 0x04, 0x5000 },
	{ 0x06, 0xf848 }, { 0x07, 0xa7ff }, { 0x08, 0x0c56 }, { 0x09, 0x539c },
	{ 0x0a, 0x20eb }, { 0x0d, 0x1766 }, { 0x0b, 0x0711 }, { 0x0f, 0x0a00 },
	{ 0x19, 0xfce0 }, { 0x1a, 0x7e40 }, { 0x1b, 0xfc01 }, { 0x1e, 0xc280 },
};

static void rtl819x_mdio_write(struct rtl819x_pcie *pcie, u8 reg, u16 val)
{
	writel(((reg & 0x1f) << RTL819X_MDIO_REG_SHIFT) |
	       ((u32)val << RTL819X_MDIO_DATA_SHIFT) |
	       RTL819X_MDIO_WRITE,
	       pcie->phy + RTL819X_MDIO_CMD);
	udelay(100);
}

static void rtl8197d_pcie1_perst(struct rtl819x_pcie *pcie)
{
	void __iomem *gpio;

	regmap_update_bits(pcie->sysc, RTL819X_SYSC_PIN_MUX, 0x7, 0x6);
	gpio = ioremap(RTL8197D_GPIO_BASE, 0x10);
	if (!gpio)
		return;

	writel(readl(gpio + RTL8197D_GPIO_PABCDCNR) & ~RTL8197D_PCIE1_PERST_BIT,
	       gpio + RTL8197D_GPIO_PABCDCNR);
	writel(readl(gpio + RTL8197D_GPIO_PABCDDIR) | RTL8197D_PCIE1_PERST_BIT,
	       gpio + RTL8197D_GPIO_PABCDDIR);
	writel(readl(gpio + RTL8197D_GPIO_PABCDDAT) & ~RTL8197D_PCIE1_PERST_BIT,
	       gpio + RTL8197D_GPIO_PABCDDAT);
	msleep(100);
	writel(readl(gpio + RTL8197D_GPIO_PABCDDAT) | RTL8197D_PCIE1_PERST_BIT,
	       gpio + RTL8197D_GPIO_PABCDDAT);
	iounmap(gpio);
}

static int rtl819x_pcie_power_on(struct rtl819x_pcie *pcie)
{
	const struct rtl819x_phy_reg *tbl;
	unsigned int i, n;
	u32 active_bit = pcie->port ? RTL819X_ACTIVE_PCIE1 : RTL819X_ACTIVE_PCIE0;
	u32 phy_reg = pcie->port ? RTL819X_SYSC_PCIE1_PHY : RTL819X_SYSC_PCIE0_PHY;
	u32 clk_bits = pcie->is_8197d ? RTL819X_8197D_CLK_BITS : RTL819X_8196E_CLK_BITS;
	int ret;

	/* 1. Turn the PCIe IP on. */
	ret = regmap_update_bits(pcie->sysc, RTL819X_SYSC_CLK_MANAGE,
				 active_bit, active_bit);
	if (ret)
		return ret;
	msleep(50);

	/* 2. MDIO reset: assert, release, then flag the load as done. */
	regmap_write(pcie->sysc, phy_reg, RTL819X_MDIO_BIT3);
	regmap_write(pcie->sysc, phy_reg,
		     RTL819X_MDIO_BIT3 | RTL819X_MDIO_RST);
	regmap_write(pcie->sysc, phy_reg,
		     RTL819X_MDIO_BIT3 | RTL819X_MDIO_LOAD_DONE |
		     RTL819X_MDIO_RST);
	msleep(50);

	/* 3. Program the PHY. */
	if (pcie->refclk_25mhz) {
		tbl = rtl8197d_phy_init_25mhz;
		n = ARRAY_SIZE(rtl8197d_phy_init_25mhz);
	} else {
		tbl = rtl819x_phy_init_40mhz;
		n = ARRAY_SIZE(rtl819x_phy_init_40mhz);
	}
	for (i = 0; i < n; i++)
		rtl819x_mdio_write(pcie, tbl[i].reg, tbl[i].val);

	/* 4. Enable shared PCIe/LX clock bits. */
	ret = regmap_update_bits(pcie->sysc, RTL819X_SYSC_CLK_MANAGE,
				 clk_bits, clk_bits);
	if (ret)
		return ret;

	/* 5. Toggle PERST for this port. */
	if (pcie->is_8197d && pcie->port == 1) {
		rtl8197d_pcie1_perst(pcie);
	} else {
		regmap_update_bits(pcie->sysc, RTL819X_SYSC_CLK_MANAGE,
				   RTL819X_PERST, 0);
		msleep(100);
		regmap_update_bits(pcie->sysc, RTL819X_SYSC_CLK_MANAGE,
				   RTL819X_PERST, RTL819X_PERST);
	}

	/* 6. PHY out of reset, LTSSM enabled. */
	writel(RTL819X_PHY_LTSSM_EN, pcie->phy + RTL819X_PHY_PWRCR);
	msleep(10);
	writel(RTL819X_PHY_LTSSM_EN | RTL819X_PHY_RESET_N,
	       pcie->phy + RTL819X_PHY_PWRCR);
	msleep(100);

	return 0;
}

static int rtl819x_pcie_wait_link(struct rtl819x_pcie *pcie)
{
	u32 val;
	int ret;

	ret = readl_poll_timeout(pcie->rc_cfg + RTL819X_RC_LTSSM, val,
				 (val & RTL819X_LTSSM_STATE) == RTL819X_LTSSM_L0,
				 10 * USEC_PER_MSEC, USEC_PER_SEC);
	if (ret) {
		u32 st = val & RTL819X_LTSSM_STATE;

		dev_warn(pcie->dev, "link training failed, LTSSM = 0x%02x\n", st);
		if (!st)
			dev_warn(pcie->dev,
				"LTSSM reads 0 -- the PCIe block is not decoding; is the IP enabled?\n");
		return ret;
	}
	return 0;
}

static void __iomem *rtl819x_pcie_map_bus(struct pci_bus *bus,
					  unsigned int devfn, int where)
{
	struct rtl819x_pcie *pcie = bus->sysdata;

	if (PCI_SLOT(devfn) || PCI_FUNC(devfn))
		return NULL;
	if (bus->number == pcie->rc_bus)
		return pcie->rc_cfg + where;
	if (bus->number == pcie->rc_bus + 1)
		return pcie->dev_cfg + where;
	return NULL;
}

static struct pci_ops rtl819x_pcie_ops = {
	.map_bus = rtl819x_pcie_map_bus,
	.read	 = pci_generic_config_read32,
	.write	 = pci_generic_config_write32,
};

static int rtl819x_pcie_start_link(struct rtl819x_pcie *pcie)
{
	unsigned int try;
	int ret;

	for (try = 0; try < RTL819X_LINK_TRIES; try++) {
		ret = rtl819x_pcie_power_on(pcie);
		if (ret)
			return ret;

		ret = rtl819x_pcie_wait_link(pcie);
		if (!ret)
			break;
	}
	return ret;
}

/*
 * The PCI core leaves the root port disabled until a driver enables the device
 * behind it, and that driver talks to the device microseconds later. On port 1
 * the device can then drop off the bus until the next PERST: all its registers
 * read 0. So enable the root port here, long before any driver comes.
 */
static void rtl819x_pcie_enable_root(struct rtl819x_pcie *pcie,
				     struct pci_bus *bus)
{
	unsigned int i;

	pcie->root = pci_get_slot(bus, PCI_DEVFN(0, 0));
	if (!pcie->root)
		return;
	if (pci_enable_device(pcie->root))
		dev_warn(pcie->dev, "cannot enable the root port\n");
	pci_set_master(pcie->root);

	if (pcie->root->subordinate)
		pcie->endpoint = pci_get_slot(pcie->root->subordinate,
					      PCI_DEVFN(0, 0));

	for (i = 0; i < RTL819X_HDR_DWORDS; i++) {
		pcie->root_hdr[i] = readl(pcie->rc_cfg + i * 4);
		pcie->endpoint_hdr[i] = readl(pcie->dev_cfg + i * 4);
	}
	/* The upper halves are status bits, cleared by writing 1 */
	pcie->root_hdr[PCI_IO_BASE / 4] &= 0xffff;
}

static void rtl819x_pcie_restore_hdr(void __iomem *cfg, const u32 *hdr)
{
	unsigned int i;

	for (i = PCI_CACHE_LINE_SIZE / 4; i < RTL819X_HDR_DWORDS; i++)
		writel(hdr[i], cfg + i * 4);
	writel(PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER, cfg + PCI_COMMAND);
	msleep(20);
}

/*
 * Bring back a device that hangs or has left the bus: PERST, link training,
 * then the config header. The driver stays bound, but must not use the device
 * meanwhile: for a Wi-Fi chip, take its interfaces down first and up again
 * afterwards.
 */
static ssize_t reset_link_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct rtl819x_pcie *pcie = dev_get_drvdata(dev);
	bool val;
	u32 id;
	int ret;

	ret = kstrtobool(buf, &val);
	if (ret)
		return ret;
	if (!val)
		return -EINVAL;
	if (!pcie || !pcie->root || !pcie->endpoint)
		return -ENODEV;

	mutex_lock(&pcie->reset_lock);
	pci_cfg_access_lock(pcie->root);
	pci_cfg_access_lock(pcie->endpoint);

	ret = rtl819x_pcie_start_link(pcie);
	if (!ret) {
		rtl819x_pcie_restore_hdr(pcie->rc_cfg, pcie->root_hdr);
		rtl819x_pcie_restore_hdr(pcie->dev_cfg, pcie->endpoint_hdr);
		id = readl(pcie->dev_cfg);
		if (id != pcie->endpoint_hdr[0])
			ret = -EIO;
	}

	pci_cfg_access_unlock(pcie->endpoint);
	pci_cfg_access_unlock(pcie->root);
	mutex_unlock(&pcie->reset_lock);

	if (ret) {
		dev_err(dev, "link reset failed: %d\n", ret);
		return ret;
	}
	dev_info(dev, "link reset, device %04x:%04x is back\n",
		 id & 0xffff, id >> 16);
	return count;
}
static DEVICE_ATTR_WO(reset_link);

static struct attribute *rtl819x_pcie_attrs[] = {
	&dev_attr_reset_link.attr,
	NULL
};
ATTRIBUTE_GROUPS(rtl819x_pcie);

static int rtl819x_pcie_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pci_host_bridge *bridge;
	struct rtl819x_pcie *pcie;
	u32 id;
	int ret;

	bridge = devm_pci_alloc_host_bridge(dev, sizeof(*pcie));
	if (!bridge)
		return -ENOMEM;

	pcie = pci_host_bridge_priv(bridge);
	pcie->dev = dev;
	mutex_init(&pcie->reset_lock);
	of_property_read_u32(dev->of_node, "realtek,pcie-port", &pcie->port);
	pcie->refclk_25mhz = of_property_read_bool(dev->of_node, "realtek,refclk-25mhz");
	pcie->is_8197d = of_device_is_compatible(dev->of_node, "realtek,rtl8197d-pcie");

	pcie->rc_cfg = devm_platform_ioremap_resource_byname(pdev, "rc-cfg");
	if (IS_ERR(pcie->rc_cfg))
		return PTR_ERR(pcie->rc_cfg);

	pcie->dev_cfg = devm_platform_ioremap_resource_byname(pdev, "dev-cfg");
	if (IS_ERR(pcie->dev_cfg))
		return PTR_ERR(pcie->dev_cfg);

	pcie->phy = devm_platform_ioremap_resource_byname(pdev, "phy");
	if (IS_ERR(pcie->phy))
		return PTR_ERR(pcie->phy);

	pcie->sysc = syscon_regmap_lookup_by_phandle(dev->of_node,
						     "realtek,syscon");
	if (IS_ERR(pcie->sysc))
		return dev_err_probe(dev, PTR_ERR(pcie->sysc),
				     "no realtek,syscon phandle\n");

	ret = rtl819x_pcie_start_link(pcie);
	if (ret)
		return dev_err_probe(dev, ret, "no link after %u tries\n",
				     RTL819X_LINK_TRIES);

	id = readl(pcie->dev_cfg);
	dev_info(dev, "link up, downstream device %04x:%04x\n",
		 id & 0xffff, id >> 16);
	if (id == 0xffffffff || !id)
		return dev_err_probe(dev, -ENODEV,
				     "link trained but config space reads 0x%08x\n", id);

	bridge->sysdata = pcie;
	bridge->ops = &rtl819x_pcie_ops;

	ret = pci_host_probe(bridge);
	if (ret)
		return ret;

	pcie->rc_bus = bridge->bus->number;
	rtl819x_pcie_enable_root(pcie, bridge->bus);
	platform_set_drvdata(pdev, pcie);
	return 0;
}

static const struct of_device_id rtl819x_pcie_of_match[] = {
	{ .compatible = "realtek,rtl8197d-pcie" },
	{ .compatible = "realtek,rtl819x-pcie" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl819x_pcie_of_match);

static struct platform_driver rtl819x_pcie_driver = {
	.probe = rtl819x_pcie_probe,
	.driver = {
		.name = DRV_NAME,
		.of_match_table = rtl819x_pcie_of_match,
		.suppress_bind_attrs = true,
		.dev_groups = rtl819x_pcie_groups,
	},
};
builtin_platform_driver(rtl819x_pcie_driver);

MODULE_DESCRIPTION("Realtek RTL819x PCIe host controller");
MODULE_LICENSE("GPL");
