// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal Spreadtrum SharkL3 MUSB peripheral glue.
 *
 * This first bring-up driver intentionally supports device mode and PIO only.
 * It does not import the vendor OTG/Type-C, charger-detection or DMA paths.
 */

#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/kernel.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/usb/ch9.h>
#include <linux/usb/musb.h>
#include <linux/usb/otg.h>
#include <linux/usb/phy.h>

#include "musb_core.h"
#include "musb_regs.h"

#define SPRD_AON_APB_PWR_CTRL                 0x0024
#define SPRD_AON_APB_APB_EB2                  0x00b0
#define SPRD_AON_APB_APB_RST2                 0x0130
#define SPRD_AP_AHB_AHB_EB                    0x0000
#define SPRD_AP_AHB_AHB_RST                   0x0004
#define SPRD_USB_PHY_TEST                    0x3024
#define SPRD_USB_PHY_CTRL                    0x3028
#define SPRD_ANLG_USB20_UTMI_CTL1             0x009c
#define SPRD_ANLG_USB20_TRIMMING              0x00a8

#define SPRD_OTG_REF_EB                       BIT(26)
#define SPRD_ANLG_APB_EB                      BIT(13)
#define SPRD_ANLG_EB                          BIT(11)
#define SPRD_USB_PHY_PD_L                     BIT(16)
#define SPRD_USB_PHY_PD_S                     BIT(17)
#define SPRD_USB_ISO_SW_EN                    BIT(28)
#define SPRD_OTG_EB                            BIT(4)
#define SPRD_OTG_UTMI_SOFT_RST                BIT(5)
#define SPRD_OTG_SOFT_RST                     BIT(4)
#define SPRD_OTG_PHY_SOFT_RST                 BIT(27)
#define SPRD_OTG_VBUS_VALID_PHYREG            BIT(28)
#define SPRD_UTMI_WIDTH_16                    BIT(30)
#define SPRD_USB20_VBUSVLDEXT                 BIT(16)
#define SPRD_USB20_DATABUS16_8                BIT(28)
#define SPRD_USB20_TUNEHSAMP                  GENMASK(28, 27)

struct sprd_musb {
	struct device *dev;
	struct platform_device *musb;
	struct clk *core_clk;
	struct regmap *aon_apb;
	struct regmap *ap_ahb;
	struct regmap *anlg_g4;
	void __iomem *phy_base;
	struct regulator *vdd;
	u32 vdd_uv;
	bool vdd_enabled;
	spinlock_t irq_lock;
	struct usb_phy xceiv;
	struct usb_otg otg;
	bool phy_inited;
};

static const struct musb_fifo_cfg sprd_musb_fifo_cfg[] = {
	MUSB_EP_FIFO_SINGLE(1, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(1, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(2, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(2, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(3, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(3, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(4, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(4, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(5, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(5, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(6, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(6, FIFO_RX, 512),
};

static const struct musb_hdrc_config sprd_musb_config = {
	.fifo_cfg = sprd_musb_fifo_cfg,
	.fifo_cfg_size = ARRAY_SIZE(sprd_musb_fifo_cfg),
	.multipoint = false,
	.dyn_fifo = true,
	.num_eps = 16,
	.ram_bits = 13,
	.maximum_speed = USB_SPEED_HIGH,
};

static void sprd_musb_phy_reset(struct sprd_musb *glue)
{
	const u32 ahb_mask = SPRD_OTG_UTMI_SOFT_RST | SPRD_OTG_SOFT_RST;

	regmap_update_bits(glue->ap_ahb, SPRD_AP_AHB_AHB_RST,
			   ahb_mask, ahb_mask);
	regmap_update_bits(glue->aon_apb, SPRD_AON_APB_APB_RST2,
			   SPRD_OTG_PHY_SOFT_RST, SPRD_OTG_PHY_SOFT_RST);
	usleep_range(20000, 30000);
	regmap_update_bits(glue->ap_ahb, SPRD_AP_AHB_AHB_RST,
			   ahb_mask, 0);
	regmap_update_bits(glue->aon_apb, SPRD_AON_APB_APB_RST2,
			   SPRD_OTG_PHY_SOFT_RST, 0);
}

static int sprd_musb_phy_init(struct usb_phy *phy)
{
	struct sprd_musb *glue = container_of(phy, struct sprd_musb, xceiv);
	u32 pwr_mask = SPRD_USB_PHY_PD_L | SPRD_USB_PHY_PD_S |
		       SPRD_USB_ISO_SW_EN;
	int ret;

	if (glue->phy_inited)
		return 0;

	if (glue->vdd) {
		if (glue->vdd_uv) {
			ret = regulator_set_voltage(glue->vdd, glue->vdd_uv,
						    glue->vdd_uv);
			if (ret)
				return ret;
		}
		ret = regulator_enable(glue->vdd);
		if (ret)
			return ret;
		glue->vdd_enabled = true;
	}

	ret = regmap_update_bits(glue->ap_ahb, SPRD_AP_AHB_AHB_EB,
				 SPRD_OTG_EB, SPRD_OTG_EB);
	if (ret)
		goto err_vdd;

	ret = regmap_update_bits(glue->aon_apb, SPRD_AON_APB_APB_EB2,
				 SPRD_ANLG_APB_EB | SPRD_ANLG_EB | SPRD_OTG_REF_EB,
				 SPRD_ANLG_APB_EB | SPRD_ANLG_EB | SPRD_OTG_REF_EB);
	if (ret)
		goto err_vdd;

	/* Release the analog PHY power-down and isolation controls. */
	ret = regmap_update_bits(glue->aon_apb, SPRD_AON_APB_PWR_CTRL,
				 pwr_mask, 0);
	if (ret)
		goto err_vdd;

	{
		u32 val = readl_relaxed(glue->phy_base + SPRD_USB_PHY_TEST);

		val |= SPRD_OTG_VBUS_VALID_PHYREG;
		writel_relaxed(val, glue->phy_base + SPRD_USB_PHY_TEST);
	}

	ret = regmap_update_bits(glue->anlg_g4, SPRD_ANLG_USB20_UTMI_CTL1,
				 SPRD_USB20_VBUSVLDEXT |
				 SPRD_USB20_DATABUS16_8,
				 SPRD_USB20_VBUSVLDEXT |
				 SPRD_USB20_DATABUS16_8);
	if (ret)
		goto err_vdd;

	{
		u32 val = readl_relaxed(glue->phy_base + SPRD_USB_PHY_CTRL);

		val |= SPRD_UTMI_WIDTH_16;
		writel_relaxed(val, glue->phy_base + SPRD_USB_PHY_CTRL);
	}

	ret = regmap_update_bits(glue->anlg_g4, SPRD_ANLG_USB20_TRIMMING,
				 SPRD_USB20_TUNEHSAMP, SPRD_USB20_TUNEHSAMP);
	if (ret)
		goto err_vdd;

	sprd_musb_phy_reset(glue);
	glue->phy_inited = true;
	dev_info(glue->dev, "SharkL3 USB2 PHY initialized for peripheral mode\n");
	return 0;

err_vdd:
	if (glue->vdd_enabled) {
		regulator_disable(glue->vdd);
		glue->vdd_enabled = false;
	}
	return ret;
}

static void sprd_musb_phy_shutdown(struct usb_phy *phy)
{
	struct sprd_musb *glue = container_of(phy, struct sprd_musb, xceiv);

	if (!glue->phy_inited)
		return;

	{
		u32 val = readl_relaxed(glue->phy_base + SPRD_USB_PHY_TEST);

		val &= ~SPRD_OTG_VBUS_VALID_PHYREG;
		writel_relaxed(val, glue->phy_base + SPRD_USB_PHY_TEST);
	}
	regmap_update_bits(glue->anlg_g4, SPRD_ANLG_USB20_UTMI_CTL1,
			   SPRD_USB20_VBUSVLDEXT, 0);
	regmap_update_bits(glue->aon_apb, SPRD_AON_APB_PWR_CTRL,
			   SPRD_USB_ISO_SW_EN, SPRD_USB_ISO_SW_EN);
	usleep_range(10000, 15000);
	regmap_update_bits(glue->aon_apb, SPRD_AON_APB_PWR_CTRL,
			   SPRD_USB_PHY_PD_L | SPRD_USB_PHY_PD_S,
			   SPRD_USB_PHY_PD_L | SPRD_USB_PHY_PD_S);
	regmap_update_bits(glue->aon_apb, SPRD_AON_APB_APB_EB2,
			   SPRD_OTG_REF_EB, 0);
	if (glue->vdd_enabled) {
		regulator_disable(glue->vdd);
		glue->vdd_enabled = false;
	}
	glue->phy_inited = false;
}

static irqreturn_t sprd_musb_interrupt(int irq, void *data)
{
	struct musb *musb = data;
	struct sprd_musb *glue = dev_get_drvdata(musb->controller->parent);
	unsigned long flags;
	u8 usb_mask;
	u16 tx_mask, rx_mask;
	irqreturn_t ret = IRQ_NONE;

	spin_lock_irqsave(&glue->irq_lock, flags);
	spin_lock(&musb->lock);

	usb_mask = musb_readb(musb->mregs, MUSB_INTRUSBE);
	musb->int_usb = musb_readb(musb->mregs, MUSB_INTRUSB) & usb_mask;
	tx_mask = musb_readw(musb->mregs, MUSB_INTRTXE);
	musb->int_tx = musb_readw(musb->mregs, MUSB_INTRTX) & tx_mask;
	rx_mask = musb_readw(musb->mregs, MUSB_INTRRXE);
	musb->int_rx = musb_readw(musb->mregs, MUSB_INTRRX) & rx_mask;

	if (musb->int_usb || musb->int_tx || musb->int_rx)
		ret = musb_interrupt(musb);

	spin_unlock(&musb->lock);
	spin_unlock_irqrestore(&glue->irq_lock, flags);
	return ret;
}

static int sprd_musb_core_init(struct musb *musb)
{
	struct sprd_musb *glue = dev_get_drvdata(musb->controller->parent);

	musb->xceiv = &glue->xceiv;
	musb->isr = sprd_musb_interrupt;
	return 0;
}

static void sprd_musb_enable(struct musb *musb)
{
	u8 power = musb_readb(musb->mregs, MUSB_POWER);

	if (musb->gadget_driver)
		power |= MUSB_POWER_SOFTCONN;
	else
		power &= ~MUSB_POWER_SOFTCONN;

	musb_writeb(musb->mregs, MUSB_POWER, power);
}

static void sprd_musb_disable(struct musb *musb)
{
	u8 power = musb_readb(musb->mregs, MUSB_POWER);

	power &= ~MUSB_POWER_SOFTCONN;
	musb_writeb(musb->mregs, MUSB_POWER, power);
}

static const struct musb_platform_ops sprd_musb_ops = {
	.init = sprd_musb_core_init,
	.enable = sprd_musb_enable,
	.disable = sprd_musb_disable,
};

static int sprd_musb_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct platform_device_info pinfo = {};
	struct musb_hdrc_platform_data pdata = {};
	struct sprd_musb *glue;
	int ret;

	glue = devm_kzalloc(dev, sizeof(*glue), GFP_KERNEL);
	if (!glue)
		return -ENOMEM;

	glue->dev = dev;
	spin_lock_init(&glue->irq_lock);

	glue->core_clk = devm_clk_get(dev, "core_clk");
	if (IS_ERR(glue->core_clk))
		return dev_err_probe(dev, PTR_ERR(glue->core_clk),
				     "failed to get MUSB core clock\n");

	{
		struct device_node *phy_np;

		phy_np = of_parse_phandle(dev->of_node, "usb-phy", 0);
		if (!phy_np)
			return dev_err_probe(dev, -EINVAL,
					     "missing usb-phy phandle\n");

		glue->phy_base = devm_of_iomap(dev, phy_np, 0, NULL);
		of_node_put(phy_np);
		if (IS_ERR(glue->phy_base))
			return dev_err_probe(dev, PTR_ERR(glue->phy_base),
					     "failed to map SharkL3 USB PHY registers\n");
	}

	ret = clk_prepare_enable(glue->core_clk);
	if (ret)
		return dev_err_probe(dev, ret, "failed to enable MUSB clock\n");

	glue->aon_apb = syscon_regmap_lookup_by_phandle(dev->of_node,
							"sprd,syscon-enable");
	if (IS_ERR(glue->aon_apb)) {
		ret = PTR_ERR(glue->aon_apb);
		goto err_clk;
	}

	glue->ap_ahb = syscon_regmap_lookup_by_phandle(dev->of_node,
						       "sprd,syscon-apahb");
	if (IS_ERR(glue->ap_ahb)) {
		ret = PTR_ERR(glue->ap_ahb);
		goto err_clk;
	}

	glue->anlg_g4 = syscon_regmap_lookup_by_phandle(dev->of_node,
							"sprd,syscon-anag4");
	if (IS_ERR(glue->anlg_g4)) {
		ret = PTR_ERR(glue->anlg_g4);
		goto err_clk;
	}

	/* The vendor DT did not expose a mandatory supply phandle. Use one
	 * when the board provides it, but keep the fixed-PHY path usable if not.
	 */
	glue->vdd = devm_regulator_get_optional(dev, "vdd");
	if (IS_ERR(glue->vdd)) {
		ret = PTR_ERR(glue->vdd);
		if (ret == -ENODEV || ret == -ENOENT) {
			glue->vdd = NULL;
		} else {
			goto err_clk;
		}
	} else {
		of_property_read_u32(dev->of_node, "sprd,vdd-voltage",
				     &glue->vdd_uv);
	}

	glue->xceiv.dev = dev;
	glue->xceiv.label = "sprd-sharkl3-usb2";
	glue->xceiv.type = USB_PHY_TYPE_USB2;
	glue->xceiv.init = sprd_musb_phy_init;
	glue->xceiv.shutdown = sprd_musb_phy_shutdown;
	glue->xceiv.otg = &glue->otg;
	glue->otg.usb_phy = &glue->xceiv;
	glue->otg.state = OTG_STATE_B_IDLE;

	platform_set_drvdata(pdev, glue);

	pdata.mode = MUSB_PERIPHERAL;
	pdata.config = &sprd_musb_config;
	pdata.platform_ops = &sprd_musb_ops;
	pdata.min_power = 100;

	pinfo.name = "musb-hdrc";
	pinfo.id = PLATFORM_DEVID_AUTO;
	pinfo.parent = dev;
	/*
	 * IRQs are not part of an OF platform device's resources: the child
	 * needs the DT node, otherwise platform_get_irq_byname("mc") fails
	 * and no UDC is ever registered.
	 */
	pinfo.fwnode = of_fwnode_handle(dev->of_node);
	pinfo.of_node_reused = true;
	pinfo.res = pdev->resource;
	pinfo.num_res = pdev->num_resources;
	pinfo.data = &pdata;
	pinfo.size_data = sizeof(pdata);

	glue->musb = platform_device_register_full(&pinfo);
	if (IS_ERR(glue->musb)) {
		ret = PTR_ERR(glue->musb);
		glue->musb = NULL;
		goto err_clk;
	}

	return 0;

err_clk:
	clk_disable_unprepare(glue->core_clk);
	return dev_err_probe(dev, ret, "failed to register SharkL3 MUSB controller\n");
}

static void sprd_musb_remove(struct platform_device *pdev)
{
	struct sprd_musb *glue = platform_get_drvdata(pdev);

	if (glue->musb)
		platform_device_unregister(glue->musb);
	clk_disable_unprepare(glue->core_clk);
}

static const struct of_device_id sprd_musb_of_match[] = {
	{ .compatible = "sprd,sharkl3-musb" },
	{ }
};
MODULE_DEVICE_TABLE(of, sprd_musb_of_match);

static struct platform_driver sprd_musb_driver = {
	.probe = sprd_musb_probe,
	.remove = sprd_musb_remove,
	.driver = {
		.name = "sprd-musb",
		.of_match_table = sprd_musb_of_match,
	},
};
module_platform_driver(sprd_musb_driver);

MODULE_DESCRIPTION("Minimal Spreadtrum SharkL3 MUSB peripheral glue");
MODULE_LICENSE("GPL");
