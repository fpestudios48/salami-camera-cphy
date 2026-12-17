// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sony imx890 Camera Sensor Driver
 *
 * Copyright (C) 2021 Intel Corporation
 */
#include <linux/unaligned.h>

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>

#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>


/*
 * Acceso directo por I2C (sin regmap/v4l2-cci): la ruta regmap provoca un
 * cuelgue duro con este sensor en CCI0. Mantiene la misma interfaz que
 * cci_read/cci_write para no tocar el resto del driver.
 */
static struct i2c_client *imx890_active_client;

static int imx890_direct_read(struct regmap *map, u32 reg, u64 *val, int *err)
{
	struct i2c_client *client = imx890_active_client;

	if (!client)
		return -ENODEV;
	u16 addr = CCI_REG_ADDR(reg);
	unsigned int len = CCI_REG_WIDTH_BYTES(reg);
	u8 wbuf[2] = { addr >> 8, addr & 0xff };
	u8 rbuf[8] = { 0 };
	struct i2c_msg msgs[2] = {
		{ .addr = client->addr, .flags = 0, .len = 2, .buf = wbuf },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = len, .buf = rbuf },
	};
	int ret;

	*val = 0;
	if (err && *err)
		return *err;
	if (len < 1 || len > sizeof(rbuf))
		return -EINVAL;
	ret = i2c_transfer(client->adapter, msgs, 2);
	if (ret != 2) {
		dev_err(&client->dev, "direct read reg 0x%04x: %d\n", addr, ret);
		if (err)
			*err = ret < 0 ? ret : -EIO;
		return ret < 0 ? ret : -EIO;
	}
	if (CCI_REG_LE & reg)
		switch (len) {
		case 2: *val = get_unaligned_le16(rbuf); break;
		case 4: *val = get_unaligned_le32(rbuf); break;
		default: *val = rbuf[0]; break;
		}
	else
		switch (len) {
		case 2: *val = get_unaligned_be16(rbuf); break;
		case 4: *val = get_unaligned_be32(rbuf); break;
		default: *val = rbuf[0]; break;
		}
	return 0;
}

static int imx890_direct_write(struct regmap *map, u32 reg, u64 val, int *err)
{
	struct i2c_client *client = imx890_active_client;

	if (!client) {
		pr_info("imx890: helper write client NULL reg=0x%x\n",
			CCI_REG_ADDR(reg));
		return -ENODEV;
	}
	u16 addr = CCI_REG_ADDR(reg);
	unsigned int len = CCI_REG_WIDTH_BYTES(reg);
	u8 buf[10];
	int ret;

	if (err && *err)
		return *err;
	if (len < 1 || len > 4)
		return -EINVAL;
	buf[0] = addr >> 8;
	buf[1] = addr & 0xff;
	if (CCI_REG_LE & reg) {
		switch (len) {
		case 2: put_unaligned_le16(val, buf + 2); break;
		case 4: put_unaligned_le32(val, buf + 2); break;
		default: buf[2] = val; break;
		}
	} else {
		switch (len) {
		case 2: put_unaligned_be16(val, buf + 2); break;
		case 4: put_unaligned_be32(val, buf + 2); break;
		default: buf[2] = val; break;
		}
	}
	ret = i2c_master_send(client, buf, 2 + len);
	if (ret != 2 + len) {
		dev_err(&client->dev, "direct write reg 0x%04x: %d\n", addr, ret);
		if (err)
			*err = ret < 0 ? ret : -EIO;
		return ret < 0 ? ret : -EIO;
	}
	return 0;
}

#define cci_read(map, reg, val, err) imx890_direct_read(map, reg, val, err)
#define cci_write(map, reg, val, err) imx890_direct_write(map, reg, val, err)

static int probe_stop = 7;
module_param(probe_stop, int, 0644);
MODULE_PARM_DESC(probe_stop, "parar el probe tras el paso N (1 cci, 2 hwcfg, 3 power, 4 detect, 5 ctrls, 6 pads, 7 pm)");
static int detect_mode = 0;
module_param(detect_mode, int, 0644);
MODULE_PARM_DESC(detect_mode, "0=regmap CCI, 1=i2c_transfer directo");
static int pwr_seq = 0;
module_param(pwr_seq, int, 0644);
MODULE_PARM_DESC(pwr_seq, "0=reset y luego MCLK, 1=MCLK y luego reset");
static int init_delay_ms = 12;
module_param(init_delay_ms, int, 0644);
MODULE_PARM_DESC(init_delay_ms, "espera tras power-on antes de I2C");
static int probe_addr = 0x10;
module_param(probe_addr, int, 0644);
MODULE_PARM_DESC(probe_addr, "direccion I2C usada en detect directo");
static int skip_cleanup = 0;
module_param(skip_cleanup, int, 0644);
MODULE_PARM_DESC(skip_cleanup, "no limpiar en los stops 5/6/7");
static int rail_mask = 63;
module_param(rail_mask, int, 0644);
MODULE_PARM_DESC(rail_mask, "bitmask de railes a encender (6 railes)");
static int hold_reset = 0;
module_param(hold_reset, int, 0644);
MODULE_PARM_DESC(hold_reset, "mantener el reset del sensor activo");
static int skip_gpio = 0;
module_param(skip_gpio, int, 0644);
MODULE_PARM_DESC(skip_gpio, "no tocar el GPIO de reset");
static int skip_rails = 0;
module_param(skip_rails, int, 0644);
MODULE_PARM_DESC(skip_rails, "no encender reguladores (preencendidos fuera)");
static int skip_detect = 0;
module_param(skip_detect, int, 0644);
MODULE_PARM_DESC(skip_detect, "no hacer la lectura I2C del ID");
static int skip_clk = 0;
module_param(skip_clk, int, 0644);
MODULE_PARM_DESC(skip_clk, "no encender MCLK2");
static int rail_settle_ms = 1;
module_param(rail_settle_ms, int, 0644);
MODULE_PARM_DESC(rail_settle_ms, "espera tras cada rail");
static int settle_ms = 0;
module_param(settle_ms, int, 0644);
MODULE_PARM_DESC(settle_ms, "espera tras todos los railes antes del reset");
static int detect_delay_ms = 0;
module_param(detect_delay_ms, int, 0644);
MODULE_PARM_DESC(detect_delay_ms, "espera antes de la transferencia de detect");
static int double_reset = 0;
module_param(double_reset, int, 0644);
MODULE_PARM_DESC(double_reset, "segundo pulso de reset tras estabilizar");

/* Streaming Mode */
#define IMX890_REG_MODE_SELECT	CCI_REG8(0x0100)
#define IMX890_MODE_STANDBY	0x00
#define IMX890_MODE_STREAMING	0x01

/* Lines per frame */
#define IMX890_REG_LPFR		CCI_REG16(0x0340)

/* Chip ID */
#define IMX890_REG_ID		CCI_REG16(0x0016)
#define IMX890_ID		0x0890

/* Exposure control */
#define IMX890_REG_EXPOSURE_CIT	CCI_REG16(0x0202)
#define IMX890_EXPOSURE_MIN	8
#define IMX890_EXPOSURE_OFFSET	22
#define IMX890_EXPOSURE_STEP	1
#define IMX890_EXPOSURE_DEFAULT	0x0648

/* Analog gain control */
#define IMX890_REG_AGAIN	CCI_REG16(0x0204)

/* Experimental test pattern (Sony TPG register 0x0600) */
#define IMX890_REG_TEST_PATTERN	CCI_REG16(0x0600)
static int test_pattern;
module_param(test_pattern, int, 0644);
#define IMX890_AGAIN_MIN	0
#define IMX890_AGAIN_MAX	978
#define IMX890_AGAIN_STEP	1
#define IMX890_AGAIN_DEFAULT	0

/* Group hold register */
#define IMX890_REG_HOLD		CCI_REG8(0x0104)

/* Input clock rate */
#define IMX890_INCLK_RATE	19200000

/* CSI2 HW configuration */
#define IMX890_LINK_FREQ_DEFAULT	600000000
#define IMX890_NUM_DATA_LANES	4

#define IMX890_REG_MIN		0x00
#define IMX890_REG_MAX		0xffff

/**
 * struct imx890_reg_list - imx890 sensor register list
 * @num_of_regs: Number of registers in the list
 * @regs: Pointer to register list
 */
struct imx890_reg_list {
	u32 num_of_regs;
	const struct cci_reg_sequence *regs;
};

/**
 * struct imx890_mode - imx890 sensor mode structure
 * @width: Frame width
 * @height: Frame height
 * @code: Format code
 * @hblank: Horizontal blanking in lines
 * @vblank: Vertical blanking in lines
 * @vblank_min: Minimum vertical blanking in lines
 * @vblank_max: Maximum vertical blanking in lines
 * @pclk: Sensor pixel clock
 * @link_freq_idx: Link frequency index
 * @reg_list: Register list for sensor mode
 */
struct imx890_mode {
	u32 width;
	u32 height;
	u32 code;
	u32 hblank;
	u32 vblank;
	u32 vblank_min;
	u32 vblank_max;
	u64 pclk;
	u32 link_freq_idx;
	struct imx890_reg_list reg_list;
};

static const char * const imx890_supply_names[] = {
	"cam_vana",	/* L3M 2.8V */
	"cam_v_custom1",/* L5M 1.8V */
	"cam_vdig",	/* L1M 1.104V */
	"cam_vio",	/* L5N 1.8V */
	"cam_vaf",	/* L6M 2.8V */
	"cam_v_custom2",/* L4M 2.8V */
};

/**
 * struct imx890 - imx890 sensor device structure
 * @dev: Pointer to generic device
 * @cci: CCI register map
 * @client: Pointer to i2c client
 * @sd: V4L2 sub-device
 * @pad: Media pad. Only one pad supported
 * @reset_gpio: Sensor reset gpio
 * @inclk: Sensor input clock
 * @supplies: Regulator supplies
 * @ctrl_handler: V4L2 control handler
 * @link_freq_ctrl: Pointer to link frequency control
 * @pclk_ctrl: Pointer to pixel clock control
 * @hblank_ctrl: Pointer to horizontal blanking control
 * @vblank_ctrl: Pointer to vertical blanking control
 * @exp_ctrl: Pointer to exposure control
 * @again_ctrl: Pointer to analog gain control
 * @vblank: Vertical blanking in lines
 * @cur_mode: Pointer to current selected sensor mode
 */
struct imx890 {
	struct device *dev;
	struct regmap *cci;
	struct i2c_client *client;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct gpio_desc *reset_gpio;
	struct clk *inclk;
	struct device *cci_dev;
	struct regulator_bulk_data supplies[ARRAY_SIZE(imx890_supply_names)];
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq_ctrl;
	struct v4l2_ctrl *pclk_ctrl;
	struct v4l2_ctrl *hblank_ctrl;
	struct v4l2_ctrl *vblank_ctrl;
	struct {
		struct v4l2_ctrl *exp_ctrl;
		struct v4l2_ctrl *again_ctrl;
	};
	u32 vblank;
	const struct imx890_mode *cur_mode;
};

static const s64 link_freq[] = {
	600000000, 1200000000, 1500000000, 1890000000, 2400000000, 3000000000,
};

static int link_freq_mhz;
module_param(link_freq_mhz, int, 0644);
MODULE_PARM_DESC(link_freq_mhz, "link frequency en MHz (0 = 600)");

static u64 imx890_sel_link_freq(void)
{
	if (link_freq_mhz <= 0)
		return IMX890_LINK_FREQ_DEFAULT;
	return (u64)link_freq_mhz * 1000000ULL;
}

static u32 imx890_sel_link_idx(void)
{
	u64 f = imx890_sel_link_freq();
	u32 i;

	for (i = 0; i < ARRAY_SIZE(link_freq); i++)
		if ((u64)link_freq[i] == f)
			return i;
	return 0;
}

/* Sensor mode registers */
static const struct cci_reg_sequence mode_8192x6144_regs[] = {
	{ CCI_REG8(0x0136), 0x0013 },
	{ CCI_REG8(0x0137), 0x0033 },
	{ CCI_REG8(0x33f0), 0x0001 },
	{ CCI_REG8(0x33f1), 0x0001 },
	{ CCI_REG8(0x0111), 0x0003 },
	{ CCI_REG8(0x30cb), 0x0001 },
	{ CCI_REG8(0x5902), 0x000e },
	{ CCI_REG8(0x5904), 0x0009 },
	{ CCI_REG8(0x5905), 0x000a },
	{ CCI_REG8(0x5906), 0x0031 },
	{ CCI_REG8(0x5907), 0x0014 },
	{ CCI_REG8(0x5a50), 0x0004 },
	{ CCI_REG8(0x5a51), 0x0004 },
	{ CCI_REG8(0x5b98), 0x0000 },
	{ CCI_REG8(0x5c49), 0x000d },
	{ CCI_REG8(0x5c57), 0x000a },
	{ CCI_REG8(0x5d60), 0x0008 },
	{ CCI_REG8(0x5d61), 0x0008 },
	{ CCI_REG8(0x5d62), 0x0008 },
	{ CCI_REG8(0x5d63), 0x0008 },
	{ CCI_REG8(0x5d64), 0x0008 },
	{ CCI_REG8(0x5d67), 0x0008 },
	{ CCI_REG8(0x5d6c), 0x0008 },
	{ CCI_REG8(0x5d6e), 0x0008 },
	{ CCI_REG8(0x5d71), 0x0008 },
	{ CCI_REG8(0x5d8e), 0x0014 },
	{ CCI_REG8(0x5dc0), 0x0006 },
	{ CCI_REG8(0x5dc1), 0x0006 },
	{ CCI_REG8(0x5dc2), 0x0006 },
	{ CCI_REG8(0x5dc3), 0x0006 },
	{ CCI_REG8(0x5dc4), 0x0006 },
	{ CCI_REG8(0x5dc7), 0x0006 },
	{ CCI_REG8(0x5dcc), 0x0006 },
	{ CCI_REG8(0x5dce), 0x0006 },
	{ CCI_REG8(0x5dd1), 0x0006 },
	{ CCI_REG8(0x60c2), 0x004a },
	{ CCI_REG8(0x60c4), 0x004a },
	{ CCI_REG8(0x60c6), 0x004a },
	{ CCI_REG8(0x60c8), 0x004a },
	{ CCI_REG8(0x60cb), 0x004a },
	{ CCI_REG8(0x60d2), 0x004a },
	{ CCI_REG8(0x60d4), 0x004a },
	{ CCI_REG8(0x60d6), 0x004a },
	{ CCI_REG8(0x60d8), 0x004a },
	{ CCI_REG8(0x60db), 0x004a },
	{ CCI_REG8(0x6305), 0x0013 },
	{ CCI_REG8(0x6307), 0x0013 },
	{ CCI_REG8(0x630a), 0x0013 },
	{ CCI_REG8(0x632f), 0x002e },
	{ CCI_REG8(0x6333), 0x002e },
	{ CCI_REG8(0x6339), 0x002e },
	{ CCI_REG8(0x6343), 0x002e },
	{ CCI_REG8(0x6347), 0x002e },
	{ CCI_REG8(0x634d), 0x002e },
	{ CCI_REG8(0x638f), 0x0095 },
	{ CCI_REG8(0x6393), 0x0095 },
	{ CCI_REG8(0x6399), 0x0095 },
	{ CCI_REG8(0x63a3), 0x0095 },
	{ CCI_REG8(0x63a7), 0x0095 },
	{ CCI_REG8(0x63ad), 0x0095 },
	{ CCI_REG8(0xbe0f), 0x0003 },
	{ CCI_REG8(0x7931), 0x0000 },
	{ CCI_REG8(0xecc6), 0x0000 },
	{ CCI_REG8(0xbe0f), 0x0002 },
	{ CCI_REG8(0x7931), 0x0000 },
	{ CCI_REG8(0xa307), 0x0030 },
	{ CCI_REG8(0xa309), 0x0030 },
	{ CCI_REG8(0xa30b), 0x0030 },
	{ CCI_REG8(0xa406), 0x0003 },
	{ CCI_REG8(0xa407), 0x0048 },
	{ CCI_REG8(0xa408), 0x0003 },
	{ CCI_REG8(0xa409), 0x0048 },
	{ CCI_REG8(0xa40a), 0x0003 },
	{ CCI_REG8(0xa40b), 0x0048 },
	{ CCI_REG8(0x0112), 0x000a },
	{ CCI_REG8(0x0113), 0x000a },
	{ CCI_REG8(0x0114), 0x0002 },
	{ CCI_REG8(0x0342), 0x003d },
	{ CCI_REG8(0x0343), 0x0000 },
	{ CCI_REG8(0x0340), 0x000d },
	{ CCI_REG8(0x0341), 0x007c },
	{ CCI_REG8(0x0344), 0x0000 },
	{ CCI_REG8(0x0345), 0x0000 },
	{ CCI_REG8(0x0346), 0x0000 },
	{ CCI_REG8(0x0347), 0x0000 },
	{ CCI_REG8(0x0348), 0x001f },
	{ CCI_REG8(0x0349), 0x00ff },
	{ CCI_REG8(0x034a), 0x0017 },
	{ CCI_REG8(0x034b), 0x00ff },
	{ CCI_REG8(0x0900), 0x0001 },
	{ CCI_REG8(0x0901), 0x0022 },
	{ CCI_REG8(0x0902), 0x0008 },
	{ CCI_REG8(0x3005), 0x0002 },
	{ CCI_REG8(0x3120), 0x0004 },
	{ CCI_REG8(0x3121), 0x0001 },
	{ CCI_REG8(0x3200), 0x0041 },
	{ CCI_REG8(0x3201), 0x0041 },
	{ CCI_REG8(0x32d6), 0x0000 },
	{ CCI_REG8(0x0408), 0x0000 },
	{ CCI_REG8(0x0409), 0x0000 },
	{ CCI_REG8(0x040a), 0x0000 },
	{ CCI_REG8(0x040b), 0x0000 },
	{ CCI_REG8(0x040c), 0x0010 },
	{ CCI_REG8(0x040d), 0x0000 },
	{ CCI_REG8(0x040e), 0x000c },
	{ CCI_REG8(0x040f), 0x0000 },
	{ CCI_REG8(0x034c), 0x0010 },
	{ CCI_REG8(0x034d), 0x0000 },
	{ CCI_REG8(0x034e), 0x000c },
	{ CCI_REG8(0x034f), 0x0000 },
	{ CCI_REG8(0x0301), 0x0005 },
	{ CCI_REG8(0x0303), 0x0004 },
	{ CCI_REG8(0x0305), 0x0003 },
	{ CCI_REG8(0x0306), 0x0001 },
	{ CCI_REG8(0x0307), 0x003c },
	{ CCI_REG8(0x030b), 0x0002 },
	{ CCI_REG8(0x030d), 0x0002 },
	{ CCI_REG8(0x030e), 0x0000 },
	{ CCI_REG8(0x030f), 0x00e0 },
	{ CCI_REG8(0x30cc), 0x0010 },
	{ CCI_REG8(0x30cd), 0x0000 },
	{ CCI_REG8(0x30ce), 0x0003 },
	{ CCI_REG8(0x30cf), 0x0000 },
	{ CCI_REG8(0x319c), 0x0001 },
	{ CCI_REG8(0xb542), 0x0001 },
	{ CCI_REG8(0xb543), 0x0002 },
	{ CCI_REG8(0xb59e), 0x0001 },
	{ CCI_REG8(0x0202), 0x000d },
	{ CCI_REG8(0x0203), 0x004c },
	{ CCI_REG8(0x0224), 0x0001 },
	{ CCI_REG8(0x0225), 0x00f4 },
	{ CCI_REG8(0x313a), 0x0001 },
	{ CCI_REG8(0x313b), 0x00f4 },
	{ CCI_REG8(0x0204), 0x0000 },
	{ CCI_REG8(0x0205), 0x0000 },
	{ CCI_REG8(0x020e), 0x0001 },
	{ CCI_REG8(0x020f), 0x0000 },
	{ CCI_REG8(0x0216), 0x0000 },
	{ CCI_REG8(0x0217), 0x0000 },
	{ CCI_REG8(0x0218), 0x0001 },
	{ CCI_REG8(0x0219), 0x0000 },
	{ CCI_REG8(0x313c), 0x0000 },
	{ CCI_REG8(0x313d), 0x0000 },
	{ CCI_REG8(0x313e), 0x0001 },
	{ CCI_REG8(0x313f), 0x0000 },
	{ CCI_REG8(0x0860), 0x0001 },
	{ CCI_REG8(0x0861), 0x002d },
	{ CCI_REG8(0x0862), 0x0001 },
	{ CCI_REG8(0x0863), 0x002d },
	{ CCI_REG8(0x30b4), 0x0001 },
	{ CCI_REG8(0x3066), 0x0000 },
	{ CCI_REG8(0x3067), 0x0030 },
	{ CCI_REG8(0x3068), 0x0000 },
	{ CCI_REG8(0x3069), 0x0030 },
	{ CCI_REG8(0x33d0), 0x0000 },
	{ CCI_REG8(0x33d1), 0x0000 },
	{ CCI_REG8(0x33d4), 0x0001 },
	{ CCI_REG8(0x33dc), 0x000a },
	{ CCI_REG8(0x33dd), 0x000a },
	{ CCI_REG8(0x33de), 0x000a },
	{ CCI_REG8(0x33df), 0x000a },
	{ CCI_REG8(0x3070), 0x0001 },
	{ CCI_REG8(0x3077), 0x0001 },
	{ CCI_REG8(0x3078), 0x0030 },
	{ CCI_REG8(0x3079), 0x0001 },
	{ CCI_REG8(0x307a), 0x0030 },
	{ CCI_REG8(0x307b), 0x0001 },
	{ CCI_REG8(0x3080), 0x0002 },
	{ CCI_REG8(0x3087), 0x0002 },
	{ CCI_REG8(0x3088), 0x0030 },
	{ CCI_REG8(0x3089), 0x0002 },
	{ CCI_REG8(0x308a), 0x0030 },
	{ CCI_REG8(0x308b), 0x0002 },
	{ CCI_REG8(0x3901), 0x002b },
	{ CCI_REG8(0x3902), 0x0000 },
	{ CCI_REG8(0x3903), 0x0012 },
	{ CCI_REG8(0x3905), 0x002b },
	{ CCI_REG8(0x3906), 0x0001 },
	{ CCI_REG8(0x3907), 0x0012 },
	{ CCI_REG8(0x3909), 0x002b },
	{ CCI_REG8(0x390a), 0x0002 },
	{ CCI_REG8(0x390b), 0x0012 },
	{ CCI_REG8(0x3911), 0x0000 },
	{ CCI_REG8(0x0100), 0x0001 },
};


/* Supported sensor mode configurations */
static const struct imx890_mode supported_mode = {
	.width = 4096,
	.height = 3072,
	.hblank = 11520,
	.vblank = 380,
	.vblank_min = 380,
	.vblank_max = 60000,
	.pclk = 800000000,
	.link_freq_idx = 0,
	.code = MEDIA_BUS_FMT_SRGGB10_1X10,
	.reg_list = {
		.num_of_regs = ARRAY_SIZE(mode_8192x6144_regs),
		.regs = mode_8192x6144_regs,
	},
};

/**
 * to_imx890() - imx890 V4L2 sub-device to imx890 device.
 * @subdev: pointer to imx890 V4L2 sub-device
 *
 * Return: pointer to imx890 device
 */
static inline struct imx890 *to_imx890(struct v4l2_subdev *subdev)
{
	return container_of(subdev, struct imx890, sd);
}

/**
 * imx890_update_controls() - Update control ranges based on streaming mode
 * @imx890: pointer to imx890 device
 * @mode: pointer to imx890_mode sensor mode
 *
 * Return: 0 if successful, error code otherwise.
 */
static int imx890_update_controls(struct imx890 *imx890,
				  const struct imx890_mode *mode)
{
	int ret;

	ret = __v4l2_ctrl_s_ctrl(imx890->link_freq_ctrl, imx890_sel_link_idx());
	if (ret)
		return ret;

	/* pixel_rate coherente con la link frequency seleccionada (10 bpp, 4 lanes) */
	{
		u64 lf = imx890_sel_link_freq();
		u64 pr = div_u64(lf * 2 * 4, 10);
		__v4l2_ctrl_s_ctrl_int64(imx890->pclk_ctrl, pr);
	}

	ret = __v4l2_ctrl_s_ctrl(imx890->hblank_ctrl, mode->hblank);
	if (ret)
		return ret;

	return __v4l2_ctrl_modify_range(imx890->vblank_ctrl, mode->vblank_min,
					mode->vblank_max, 1, mode->vblank);
}

/**
 * imx890_update_exp_gain() - Set updated exposure and gain
 * @imx890: pointer to imx890 device
 * @exposure: updated exposure value
 * @gain: updated analog gain value
 *
 * Return: 0 if successful, error code otherwise.
 */
static int imx890_update_exp_gain(struct imx890 *imx890, u32 exposure, u32 gain)
{
	u32 lpfr;
	int ret = 0;
	int ret_hold;

	lpfr = imx890->vblank + imx890->cur_mode->height;

	dev_dbg(imx890->dev, "Set exp %u, analog gain %u, lpfr %u\n",
		exposure, gain, lpfr);

	cci_write(imx890->cci, IMX890_REG_HOLD, 1, &ret);

	cci_write(imx890->cci, IMX890_REG_LPFR, lpfr, &ret);

	cci_write(imx890->cci, IMX890_REG_EXPOSURE_CIT, exposure, &ret);

	cci_write(imx890->cci, IMX890_REG_AGAIN, gain, &ret);

	ret_hold = cci_write(imx890->cci, IMX890_REG_HOLD, 0, NULL);
	if (ret_hold)
		return ret_hold;

	return ret;
}

static int imx890_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx890 *imx890 =
		container_of(ctrl->handler, struct imx890, ctrl_handler);
	u32 analog_gain;
	u32 exposure;
	int ret;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		imx890->vblank = imx890->vblank_ctrl->val;

		dev_dbg(imx890->dev, "Received vblank %u, new lpfr %u\n",
			imx890->vblank,
			imx890->vblank + imx890->cur_mode->height);

		ret = __v4l2_ctrl_modify_range(imx890->exp_ctrl,
					       IMX890_EXPOSURE_MIN,
					       imx890->vblank +
					       imx890->cur_mode->height -
					       IMX890_EXPOSURE_OFFSET,
					       1, IMX890_EXPOSURE_DEFAULT);
		break;
	case V4L2_CID_LINK_FREQ:
	case V4L2_CID_HBLANK:
		/* Informativos/read-only: no hay registro que escribir. */
		return 0;
	case V4L2_CID_EXPOSURE:
		/* Set controls only if sensor is in power on state */
		if (!pm_runtime_get_if_in_use(imx890->dev))
			return 0;

		exposure = ctrl->val;
		analog_gain = imx890->again_ctrl->val;

		dev_dbg(imx890->dev, "Received exp %u, analog gain %u\n",
			exposure, analog_gain);

		ret = imx890_update_exp_gain(imx890, exposure, analog_gain);
		dev_info(imx890->dev, "set_ctrl exp=%u gain=%u ret=%d\n",
			 exposure, analog_gain, ret);

		pm_runtime_put(imx890->dev);

		break;
	default:
		dev_err(imx890->dev, "Invalid control %d\n", ctrl->id);
		ret = -EINVAL;
	}

	return ret;
}

/* V4l2 subdevice control ops*/
static const struct v4l2_ctrl_ops imx890_ctrl_ops = {
	.s_ctrl = imx890_set_ctrl,
};

static int imx890_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;

	code->code = supported_mode.code;

	return 0;
}

static int imx890_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_frame_size_enum *fsize)
{
	if (fsize->index > 0)
		return -EINVAL;

	if (fsize->code != supported_mode.code)
		return -EINVAL;

	fsize->min_width = supported_mode.width;
	fsize->max_width = fsize->min_width;
	fsize->min_height = supported_mode.height;
	fsize->max_height = fsize->min_height;

	return 0;
}

/**
 * imx890_fill_pad_format() - Fill subdevice pad format
 *                            from selected sensor mode
 * @imx890: pointer to imx890 device
 * @mode: pointer to imx890_mode sensor mode
 * @fmt: V4L2 sub-device format need to be filled
 */
static void imx890_fill_pad_format(struct imx890 *imx890,
				   const struct imx890_mode *mode,
				   struct v4l2_subdev_format *fmt)
{
	fmt->format.width = mode->width;
	fmt->format.height = mode->height;
	fmt->format.code = mode->code;
	fmt->format.field = V4L2_FIELD_NONE;
	fmt->format.colorspace = V4L2_COLORSPACE_RAW;
	fmt->format.ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->format.quantization = V4L2_QUANTIZATION_DEFAULT;
	fmt->format.xfer_func = V4L2_XFER_FUNC_NONE;
}

static int imx890_get_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_format *fmt)
{
	struct imx890 *imx890 = to_imx890(sd);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		struct v4l2_mbus_framefmt *framefmt;

		framefmt = v4l2_subdev_state_get_format(sd_state, fmt->pad);
		fmt->format = *framefmt;
	} else {
		imx890_fill_pad_format(imx890, imx890->cur_mode, fmt);
	}

	return 0;
}

static int imx890_set_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_format *fmt)
{
	struct imx890 *imx890 = to_imx890(sd);
	const struct imx890_mode *mode;
	int ret = 0;

	mode = &supported_mode;
	imx890_fill_pad_format(imx890, mode, fmt);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		struct v4l2_mbus_framefmt *framefmt;

		framefmt = v4l2_subdev_state_get_format(sd_state, fmt->pad);
		*framefmt = fmt->format;
	} else {
		ret = imx890_update_controls(imx890, mode);
		if (!ret)
			imx890->cur_mode = mode;
	}

	return ret;
}

static int imx890_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *sd_state)
{
	struct imx890 *imx890 = to_imx890(sd);
	struct v4l2_subdev_format fmt = { 0 };

	fmt.which = sd_state ? V4L2_SUBDEV_FORMAT_TRY : V4L2_SUBDEV_FORMAT_ACTIVE;
	imx890_fill_pad_format(imx890, &supported_mode, &fmt);

	return imx890_set_pad_format(sd, sd_state, &fmt);
}

/**
 * imx890_enable_streams() - Enable specified streams for the sensor
 * @sd: pointer to the V4L2 subdevice
 * @state: pointer to the subdevice state
 * @pad: pad number for which streams are enabled
 * @streams_mask: bitmask specifying the streams to enable
 *
 * Return: 0 if successful, error code otherwise.
 */
static int imx890_enable_streams(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 u32 pad, u64 streams_mask)
{
	const struct imx890_reg_list *reg_list;
	struct imx890 *imx890 = to_imx890(sd);
	int ret;

	imx890_active_client = to_i2c_client(imx890->dev);
	ret = pm_runtime_resume_and_get(imx890->dev);
	dev_info(imx890->dev, "stream: rpm=%d\n", ret);
	if (ret < 0)
		return ret;

	/* Write sensor mode registers */
	reg_list = &imx890->cur_mode->reg_list;
	ret = cci_multi_reg_write(imx890->cci, reg_list->regs,
				  reg_list->num_of_regs, NULL);
	dev_info(imx890->dev, "stream: multi_reg=%d\n", ret);
	if (ret) {
		dev_err(imx890->dev, "fail to write initial registers\n");
		goto err_rpm_put;
	}

	if (test_pattern) {
		dev_info(imx890->dev, "stream: test_pattern=%d\n", test_pattern);
		cci_write(imx890->cci, CCI_REG16(0x0601), 1, &ret);
		cci_write(imx890->cci, IMX890_REG_TEST_PATTERN, test_pattern, &ret);
	}

	/* Setup handler will write actual exposure and gain */
	ret =  __v4l2_ctrl_handler_setup(imx890->sd.ctrl_handler);
	dev_info(imx890->dev, "stream: ctrl_setup=%d\n", ret);
	if (ret) {
		dev_err(imx890->dev, "fail to setup handler\n");
		goto err_rpm_put;
	}

	/* Delay is required before streaming*/
	usleep_range(7400, 8000);

	/* Start streaming */
	ret = cci_write(imx890->cci, IMX890_REG_MODE_SELECT,
			IMX890_MODE_STREAMING, NULL);
	dev_info(imx890->dev, "stream: mode_select=%d\n", ret);
	if (ret) {
		dev_err(imx890->dev, "fail to start streaming\n");
		goto err_rpm_put;
	}

	return 0;

err_rpm_put:
	pm_runtime_put(imx890->dev);

	return ret;
}

/**
 * imx890_disable_streams() - Enable specified streams for the sensor
 * @sd: pointer to the V4L2 subdevice
 * @state: pointer to the subdevice state
 * @pad: pad number for which streams are disabled
 * @streams_mask: bitmask specifying the streams to disable
 *
 * Return: 0 if successful, error code otherwise.
 */
static int imx890_disable_streams(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  u32 pad, u64 streams_mask)
{
	struct imx890 *imx890 = to_imx890(sd);
	int ret;

	ret = cci_write(imx890->cci, IMX890_REG_MODE_SELECT,
			IMX890_MODE_STANDBY, NULL);

	if (ret)
		dev_err(imx890->dev, "failed to set stream off\n");

	pm_runtime_put(imx890->dev);

	return 0;
}

/**
 * imx890_detect() - Detect imx890 sensor
 * @imx890: pointer to imx890 device
 *
 * Return: 0 if successful, -EIO if sensor id does not match
 */
static int imx890_detect(struct imx890 *imx890)
{
	int ret;
	u64 val;

	if (detect_delay_ms)
		msleep(detect_delay_ms);
	if (skip_detect) {
		dev_info(imx890->dev, "detect omitido\n");
		return -ENODEV;
	}

	if (detect_mode == 1) {
		struct i2c_client *client = to_i2c_client(imx890->dev);
		u16 reg = IMX890_REG_ID & 0xffff;
		u8 wbuf[2] = { reg >> 8, reg & 0xff };
		u8 rbuf[2] = { 0 };
		struct i2c_msg msgs[2] = {
			{ .addr = probe_addr, .flags = 0, .len = 2, .buf = wbuf },
			{ .addr = probe_addr, .flags = I2C_M_RD, .len = 2, .buf = rbuf },
		};

		ret = i2c_transfer(client->adapter, msgs, 2);
		val = ((u16)rbuf[0] << 8) | rbuf[1];
		dev_info(imx890->dev, "detect directo: ret=%d val=0x%04llx\n",
			 ret, val);
		if (ret != 2)
			return -EIO;
		if (val != IMX890_ID)
			return -ENODEV;
		return 0;
	}

	ret = cci_read(imx890->cci, IMX890_REG_ID, &val, NULL);
	if (ret)
		return dev_err_probe(imx890->dev, ret,
				     "failed to read chip id %x\n",
				     IMX890_ID);

	if (val != IMX890_ID) {
		return dev_warn_probe(imx890->dev, -ENODEV,
				     "chip id mismatch: %x!=%llx",
				     IMX890_ID, val);
	}

	return 0;
}

/**
 * imx890_parse_hw_config() - Parse HW configuration and check if supported
 * @imx890: pointer to imx890 device
 *
 * Return: 0 if successful, error code otherwise.
 */
static int imx890_parse_hw_config(struct imx890 *imx890)
{
	struct fwnode_handle *fwnode = dev_fwnode(imx890->dev);
	struct v4l2_fwnode_endpoint bus_cfg = {
		.bus_type = V4L2_MBUS_CSI2_DPHY
	};
	struct fwnode_handle *ep;
	unsigned long rate;
	unsigned int i;
	int ret;

	if (!fwnode)
		return -ENXIO;

	/* Request optional reset pin */
	imx890->reset_gpio = devm_gpiod_get_optional(imx890->dev, "reset",
						     GPIOD_OUT_HIGH);
	if (IS_ERR(imx890->reset_gpio)) {
		dev_err(imx890->dev, "failed to get reset gpio %pe\n",
			imx890->reset_gpio);
		return PTR_ERR(imx890->reset_gpio);
	}

	/* Get sensor input clock */
	imx890->inclk = devm_v4l2_sensor_clk_get(imx890->dev, NULL);
	if (IS_ERR(imx890->inclk))
		return dev_err_probe(imx890->dev, PTR_ERR(imx890->inclk),
				     "could not get inclk\n");

	rate = clk_get_rate(imx890->inclk);
	if (rate != IMX890_INCLK_RATE) {
		dev_err(imx890->dev, "inclk frequency mismatch\n");
		return -EINVAL;
	}

	/* Get optional DT defined regulators */
	for (i = 0; i < ARRAY_SIZE(imx890_supply_names); i++)
		imx890->supplies[i].supply = imx890_supply_names[i];

	ret = devm_regulator_bulk_get(imx890->dev,
				      ARRAY_SIZE(imx890_supply_names),
				      imx890->supplies);
	if (ret)
		return ret;

	ep = fwnode_graph_get_next_endpoint(fwnode, NULL);
	if (!ep)
		return -ENXIO;

	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus_cfg);
	fwnode_handle_put(ep);
	if (ret)
		return ret;

	if (bus_cfg.bus.mipi_csi2.num_data_lanes != IMX890_NUM_DATA_LANES) {
		dev_err(imx890->dev,
			"number of CSI2 data lanes %d is not supported\n",
			bus_cfg.bus.mipi_csi2.num_data_lanes);
		ret = -EINVAL;
		goto done_endpoint_free;
	}

	if (!bus_cfg.nr_of_link_frequencies) {
		dev_err(imx890->dev, "no link frequencies defined\n");
		ret = -EINVAL;
		goto done_endpoint_free;
	}

	for (i = 0; i < bus_cfg.nr_of_link_frequencies; i++)
		if (bus_cfg.link_frequencies[i] == imx890_sel_link_freq())
			goto done_endpoint_free;

	ret = -EINVAL;

done_endpoint_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);

	return ret;
}

/* V4l2 subdevice ops */
static const struct v4l2_subdev_video_ops imx890_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_pad_ops imx890_pad_ops = {
	.enum_mbus_code = imx890_enum_mbus_code,
	.enum_frame_size = imx890_enum_frame_size,
	.get_fmt = imx890_get_pad_format,
	.set_fmt = imx890_set_pad_format,
	.enable_streams = imx890_enable_streams,
	.disable_streams = imx890_disable_streams,
};

static const struct v4l2_subdev_ops imx890_subdev_ops = {
	.video = &imx890_video_ops,
	.pad = &imx890_pad_ops,
};

static const struct v4l2_subdev_internal_ops imx890_internal_ops = {
	.init_state = imx890_init_state,
};

static int imx890_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx890 *imx890 = to_imx890(sd);
	int ret;

	if (skip_rails) {
		dev_info(dev, "railes preencendidos: no se tocan\n");
	} else {
		int i;

		/* Secuencia del vendor: cada rail con 1 ms de asentamiento. */
		for (i = 0; i < ARRAY_SIZE(imx890_supply_names); i++) {
			if (!(rail_mask & BIT(i)))
				continue;
			ret = regulator_enable(imx890->supplies[i].consumer);
			dev_info(dev, "rail %d %s enable=%d\n", i,
				 imx890_supply_names[i], ret);
			if (ret < 0)
				return ret;
			msleep(rail_settle_ms);
		}
		msleep(settle_ms);
	}

	if (skip_gpio) {
		dev_info(dev, "GPIO de reset sin tocar\n");
	} else if (hold_reset) {
		dev_info(dev, "reset mantenido activo\n");
		gpiod_set_value_cansleep(imx890->reset_gpio, 1);
	} else if (pwr_seq == 1) {
		dev_info(imx890->dev, "clk enable...\n");
		ret = clk_prepare_enable(imx890->inclk);
		dev_info(imx890->dev, "clk ret=%d\n", ret);
		if (ret) {
			dev_err(imx890->dev, "fail to enable inclk\n");
			goto error_reset;
		}
		dev_info(imx890->dev, "gpio reset 0...\n");
		gpiod_set_value_cansleep(imx890->reset_gpio, 0);
		dev_info(imx890->dev, "gpio reset ok\n");
	} else {
		dev_info(imx890->dev, "gpio reset 0...\n");
		gpiod_set_value_cansleep(imx890->reset_gpio, 0);
		dev_info(imx890->dev, "gpio reset ok\n");

		if (skip_clk) {
			dev_info(imx890->dev, "MCLK2 sin encender\n");
		} else {
			dev_info(imx890->dev, "clk enable...\n");
			ret = clk_prepare_enable(imx890->inclk);
			dev_info(imx890->dev, "clk ret=%d\n", ret);
			if (ret) {
				dev_err(imx890->dev, "fail to enable inclk\n");
				goto error_reset;
			}
		}
	}

	msleep(init_delay_ms);

	if (double_reset && !skip_gpio) {
		dev_info(dev, "segundo pulso de reset\n");
		gpiod_set_value_cansleep(imx890->reset_gpio, 1);
		msleep(5);
		gpiod_set_value_cansleep(imx890->reset_gpio, 0);
		msleep(20);
	}

	return 0;

error_reset:
	gpiod_set_value_cansleep(imx890->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(imx890_supply_names),
			       imx890->supplies);

	return ret;
}

static int imx890_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx890 *imx890 = to_imx890(sd);

	clk_disable_unprepare(imx890->inclk);

	gpiod_set_value_cansleep(imx890->reset_gpio, 1);

	regulator_bulk_disable(ARRAY_SIZE(imx890_supply_names),
			       imx890->supplies);

	return 0;
}

/**
 * imx890_init_controls() - Initialize sensor subdevice controls
 * @imx890: pointer to imx890 device
 *
 * Return: 0 if successful, error code otherwise.
 */
static int imx890_init_controls(struct imx890 *imx890)
{
	struct v4l2_ctrl_handler *ctrl_hdlr = &imx890->ctrl_handler;
	const struct imx890_mode *mode = imx890->cur_mode;
	u32 lpfr;
	int ret;

	ret = v4l2_ctrl_handler_init(ctrl_hdlr, 6);
	if (ret)
		return ret;

	/* Initialize exposure and gain */
	lpfr = mode->vblank + mode->height;
	imx890->exp_ctrl = v4l2_ctrl_new_std(ctrl_hdlr,
					     &imx890_ctrl_ops,
					     V4L2_CID_EXPOSURE,
					     IMX890_EXPOSURE_MIN,
					     lpfr - IMX890_EXPOSURE_OFFSET,
					     IMX890_EXPOSURE_STEP,
					     IMX890_EXPOSURE_DEFAULT);

	imx890->again_ctrl = v4l2_ctrl_new_std(ctrl_hdlr,
					       &imx890_ctrl_ops,
					       V4L2_CID_ANALOGUE_GAIN,
					       IMX890_AGAIN_MIN,
					       IMX890_AGAIN_MAX,
					       IMX890_AGAIN_STEP,
					       IMX890_AGAIN_DEFAULT);

	if (imx890->exp_ctrl && imx890->again_ctrl)
		v4l2_ctrl_cluster(2, &imx890->exp_ctrl);
	else
		dev_err(imx890->dev, "controles de exposicion no creados\n");

	imx890->vblank_ctrl = v4l2_ctrl_new_std(ctrl_hdlr,
						&imx890_ctrl_ops,
						V4L2_CID_VBLANK,
						mode->vblank_min,
						mode->vblank_max,
						1, mode->vblank);

	/* Read only controls */
	imx890->pclk_ctrl = v4l2_ctrl_new_std(ctrl_hdlr,
					      &imx890_ctrl_ops,
					      V4L2_CID_PIXEL_RATE,
					      1, 4000000000ULL,
					      1, mode->pclk);

	imx890->link_freq_ctrl = v4l2_ctrl_new_int_menu(ctrl_hdlr,
							&imx890_ctrl_ops,
							V4L2_CID_LINK_FREQ,
							ARRAY_SIZE(link_freq) -
							1,
							imx890_sel_link_idx(),
							link_freq);
	if (imx890->link_freq_ctrl)
		imx890->link_freq_ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	imx890->hblank_ctrl = v4l2_ctrl_new_std(ctrl_hdlr,
						&imx890_ctrl_ops,
						V4L2_CID_HBLANK,
						IMX890_REG_MIN,
						IMX890_REG_MAX,
						1, mode->hblank);
	if (imx890->hblank_ctrl)
		imx890->hblank_ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	if (ctrl_hdlr->error) {
		dev_err(imx890->dev, "control init failed: %d\n",
			ctrl_hdlr->error);
		v4l2_ctrl_handler_free(ctrl_hdlr);
		return ctrl_hdlr->error;
	}

	imx890->sd.ctrl_handler = ctrl_hdlr;

	return 0;
}

static int imx890_probe(struct i2c_client *client)
{
	struct imx890 *imx890;
	const char *name;
	int ret;

	imx890 = devm_kzalloc(&client->dev, sizeof(*imx890), GFP_KERNEL);
	if (!imx890)
		return -ENOMEM;

	imx890->dev = &client->dev;
	name = device_get_match_data(&client->dev);
	if (!name)
		/* bring-up: aceptar ID desconocido */

	imx890_active_client = client;
	imx890->cci = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(imx890->cci))
		return dev_err_probe(imx890->dev, PTR_ERR(imx890->cci),
				     "Failed to init CCI\n");
	dev_info(imx890->dev, "probe: step1 cci ok (stop=%d)\n", probe_stop);
	if (probe_stop == 1)
		return -EIO;

	/* Initialize subdev */
	v4l2_i2c_subdev_init(&imx890->sd, client, &imx890_subdev_ops);
	imx890->sd.internal_ops = &imx890_internal_ops;

	ret = imx890_parse_hw_config(imx890);
	if (ret) {
		dev_err(imx890->dev, "HW configuration is not supported\n");
		return ret;
	}
	dev_info(imx890->dev, "probe: step2 hwcfg ok (stop=%d)\n", probe_stop);
	if (probe_stop == 2)
		return -EIO;

	/*\n	 * El GDSC de CAMCC es un power-domain del CCI: mantenerlo activo\n	 * antes de encender MCLK2 (el vendor lo modela como cam_clk-supply).\n	 */
	imx890->cci_dev = client->adapter->dev.parent;
	if (imx890->cci_dev) {
		ret = pm_runtime_resume_and_get(imx890->cci_dev);
		dev_info(imx890->dev, "cci pm resume=%d\n", ret);
	}

	ret = imx890_power_on(imx890->dev);
	if (ret)
		return dev_err_probe(imx890->dev, ret,
				     "failed to power-on the sensor\n");
	dev_info(imx890->dev, "probe: step3 power ok (stop=%d)\n", probe_stop);
	if (probe_stop == 3) {
		imx890_power_off(imx890->dev);
		return -EIO;
	}

	/* Check module identity */
	ret = imx890_detect(imx890);
	if (ret) {
		dev_err(imx890->dev, "failed to find sensor: %d\n", ret);
		goto error_power_off;
	}
	dev_info(imx890->dev, "probe: step4 detect ok (stop=%d)\n", probe_stop);
	if (probe_stop == 4) {
		if (!skip_cleanup)
			imx890_power_off(imx890->dev);
		return -EIO;
	}

	/* Set default mode to max resolution */
	imx890->cur_mode = &supported_mode;
	imx890->vblank = imx890->cur_mode->vblank;

	ret = imx890_init_controls(imx890);
	if (ret) {
		dev_err(imx890->dev, "failed to init controls: %d\n", ret);
		goto error_power_off;
	}
	dev_info(imx890->dev, "probe: step5 ctrls ok (stop=%d)\n", probe_stop);
	if (probe_stop == 5) {
		if (!skip_cleanup) {
			v4l2_ctrl_handler_free(&imx890->ctrl_handler);
			imx890_power_off(imx890->dev);
		}
		return -EIO;
	}

	/* Initialize subdev */
	imx890->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	imx890->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;

	v4l2_i2c_subdev_set_name(&imx890->sd, client, name, NULL);

	/* Initialize source pad */
	imx890->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&imx890->sd.entity, 1, &imx890->pad);
	if (ret) {
		dev_err(imx890->dev, "failed to init entity pads: %d\n", ret);
		goto error_handler_free;
	}
	dev_info(imx890->dev, "probe: step6 pads ok (stop=%d)\n", probe_stop);
	if (probe_stop == 6) {
		if (!skip_cleanup) {
			media_entity_cleanup(&imx890->sd.entity);
			v4l2_ctrl_handler_free(&imx890->ctrl_handler);
			imx890_power_off(imx890->dev);
		}
		return -EIO;
	}

	imx890->sd.state_lock = imx890->ctrl_handler.lock;
	ret = v4l2_subdev_init_finalize(&imx890->sd);
	if (ret < 0) {
		dev_err_probe(imx890->dev, ret, "subdev init error\n");
		goto error_media_entity;
	}

	pm_runtime_set_active(imx890->dev);
	pm_runtime_enable(imx890->dev);
	dev_info(imx890->dev, "probe: step7 pm ok (stop=%d)\n", probe_stop);
	if (probe_stop == 7) {
		pm_runtime_disable(imx890->dev);
		pm_runtime_set_suspended(imx890->dev);
		v4l2_subdev_cleanup(&imx890->sd);
		media_entity_cleanup(&imx890->sd.entity);
		v4l2_ctrl_handler_free(&imx890->ctrl_handler);
		imx890_power_off(imx890->dev);
		return -EIO;
	}

	ret = v4l2_async_register_subdev_sensor(&imx890->sd);
	if (ret < 0) {
		dev_err_probe(imx890->dev, ret,
			      "failed to register sub-device\n");
		goto error_subdev_cleanup;
	}

	pm_runtime_idle(imx890->dev);
	if (imx890->cci_dev)
		pm_runtime_put_autosuspend(imx890->cci_dev);

	return 0;

error_subdev_cleanup:
	v4l2_subdev_cleanup(&imx890->sd);
	pm_runtime_disable(imx890->dev);
	pm_runtime_set_suspended(imx890->dev);
error_media_entity:
	media_entity_cleanup(&imx890->sd.entity);
error_handler_free:
	v4l2_ctrl_handler_free(imx890->sd.ctrl_handler);
error_power_off:
	imx890_power_off(imx890->dev);

	return ret;
}

static void imx890_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);

	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		imx890_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
}

static const struct dev_pm_ops imx890_pm_ops = {
	SET_RUNTIME_PM_OPS(imx890_power_off, imx890_power_on, NULL)
};

static const struct of_device_id imx890_of_match[] = {
	{ .compatible = "sony,imx890", .data = "imx890" },
	{ .compatible = "sony,imx577", .data = "imx577" },
	{ }
};

MODULE_DEVICE_TABLE(of, imx890_of_match);

static struct i2c_driver imx890_driver = {
	.probe = imx890_probe,
	.remove = imx890_remove,
	.driver = {
		.name = "imx890",
		.pm = &imx890_pm_ops,
		.of_match_table = imx890_of_match,
	},
};

module_i2c_driver(imx890_driver);

MODULE_DESCRIPTION("Sony imx890 sensor driver");
MODULE_LICENSE("GPL");
