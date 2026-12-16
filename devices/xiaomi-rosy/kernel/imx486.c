// SPDX-License-Identifier: GPL-2.0
/*
 * Sony IMX486 12MP MIPI CSI-2 image sensor driver (Xiaomi Rosy)
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>

#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>

#define IMX486_XVCLK_FREQ		24000000
#define IMX486_LINK_FREQ_624MHZ		624000000ULL
#define IMX486_LINK_FREQ_252MHZ		252000000ULL
#define IMX486_DATA_LANES		4

#define IMX486_REG_CHIP_ID		0x0016
#define IMX486_CHIP_ID			0x0486

#define IMX486_REG_MODE_SELECT		0x0100
#define IMX486_MODE_STANDBY		0x00
#define IMX486_MODE_STREAMING		0x01

#define IMX486_REG_EXPOSURE		0x0202
#define IMX486_EXPOSURE_MIN		4
#define IMX486_EXPOSURE_MAX_MARGIN	10
#define IMX486_EXPOSURE_STEP		1

#define IMX486_REG_ANALOG_GAIN		0x0204
#define IMX486_ANAL_GAIN_MIN		0
#define IMX486_ANAL_GAIN_MAX		480
#define IMX486_ANAL_GAIN_STEP		1
#define IMX486_ANAL_GAIN_DEFAULT	0

#define IMX486_REG_VTS			0x0340
#define IMX486_VTS_MAX			0xffff

#define IMX486_REG_TEST_PATTERN		0x0600

#define to_imx486(_sd)			container_of(_sd, struct imx486, sd)

static const char * const imx486_supply_names[] = {
	"avdd",
	"dovdd",
	"dvdd",
};
#define IMX486_NUM_SUPPLIES		ARRAY_SIZE(imx486_supply_names)

struct imx486_reg {
	u16 address;
	u8 val;
};

struct imx486_reg_list {
	u32 num_of_regs;
	const struct imx486_reg *regs;
};

struct imx486_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts_def;
	u32 vts_min;
	u32 link_freq_index;
	u64 pixel_rate;
	struct imx486_reg_list reg_list;
};

struct imx486 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *analogue_gain;
	struct device *dev;
	struct clk *xvclk;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *standby_gpio;
	struct gpio_desc *vana_gpio;
	struct regulator_bulk_data supplies[IMX486_NUM_SUPPLIES];
	struct regulator *vaf_supply;
	const struct imx486_mode *cur_mode;
	struct mutex mutex;
	bool streaming;
};

static const struct imx486_reg imx486_init_regs[] = {
	{ 0x0136, 0x18 },
	{ 0x0137, 0x00 },
	{ 0x3040, 0x01 },
	{ 0x3041, 0x04 },
	{ 0x4340, 0x01 },
	{ 0x4341, 0x02 },
	{ 0x4342, 0x04 },
	{ 0x4344, 0x00 },
	{ 0x4345, 0x2c },
	{ 0x4346, 0x00 },
	{ 0x4347, 0x26 },
	{ 0x434c, 0x00 },
	{ 0x434d, 0x31 },
	{ 0x434e, 0x00 },
	{ 0x434f, 0x2c },
	{ 0x4350, 0x00 },
	{ 0x4351, 0x0a },
	{ 0x4354, 0x00 },
	{ 0x4355, 0x2a },
	{ 0x4356, 0x00 },
	{ 0x4357, 0x1f },
	{ 0x435c, 0x00 },
	{ 0x435d, 0x2f },
	{ 0x435e, 0x00 },
	{ 0x435f, 0x2a },
	{ 0x4360, 0x00 },
	{ 0x4361, 0x0a },
	{ 0x4600, 0x2a },
	{ 0x4601, 0x30 },
	{ 0x4920, 0x0a },
	{ 0x4926, 0x01 },
	{ 0x4929, 0x01 },
	{ 0x4938, 0x01 },
	{ 0x4959, 0x15 },
	{ 0x4a38, 0x0a },
	{ 0x4a39, 0x05 },
	{ 0x4a3c, 0x0f },
	{ 0x4a3d, 0x05 },
	{ 0x4a3e, 0x05 },
	{ 0x4a40, 0x0f },
	{ 0x4a4a, 0x01 },
	{ 0x4a4b, 0x01 },
	{ 0x4a4c, 0x01 },
	{ 0x4a4d, 0x01 },
	{ 0x4a4e, 0x01 },
	{ 0x4a4f, 0x01 },
	{ 0x4a50, 0x01 },
	{ 0x4a51, 0x01 },
	{ 0x4a76, 0x16 },
	{ 0x4a77, 0x16 },
	{ 0x4a78, 0x16 },
	{ 0x4a79, 0x16 },
	{ 0x4a7a, 0x16 },
	{ 0x4a7b, 0x16 },
	{ 0x4a7c, 0x16 },
	{ 0x4a7d, 0x16 },
	{ 0x555e, 0x01 },
	{ 0x5563, 0x01 },
	{ 0x70da, 0x02 },
	{ 0x500f, 0x00 },
};

static const struct imx486_reg imx486_4032x3016_regs[] = {
	{ 0x0112, 0x0a },
	{ 0x0113, 0x0a },
	{ 0x0114, 0x03 },
	{ 0x0342, 0x10 },
	{ 0x0343, 0x60 },
	{ 0x0340, 0x0c },
	{ 0x0341, 0x6c },
	{ 0x0344, 0x00 },
	{ 0x0345, 0x00 },
	{ 0x0346, 0x00 },
	{ 0x0347, 0x00 },
	{ 0x0348, 0x0f },
	{ 0x0349, 0xbf },
	{ 0x034a, 0x0b },
	{ 0x034b, 0xc7 },
	{ 0x0220, 0x00 },
	{ 0x0222, 0x01 },
	{ 0x0900, 0x00 },
	{ 0x0901, 0x11 },
	{ 0x0902, 0x00 },
	{ 0x3130, 0x01 },
	{ 0x034c, 0x0f },
	{ 0x034d, 0xc0 },
	{ 0x034e, 0x0b },
	{ 0x034f, 0xc8 },
	{ 0x0301, 0x06 },
	{ 0x0303, 0x02 },
	{ 0x0305, 0x04 },
	{ 0x0306, 0x00 },
	{ 0x0307, 0xc8 },
	{ 0x030b, 0x01 },
	{ 0x030d, 0x02 },
	{ 0x030e, 0x00 },
	{ 0x030f, 0x68 },
	{ 0x0310, 0x01 },
	{ 0x0700, 0x03 },
	{ 0x0701, 0x28 },
	{ 0x0820, 0x13 },
	{ 0x0821, 0x80 },
	{ 0x3100, 0x04 },
	{ 0x7036, 0x00 },
	{ 0x704e, 0x00 },
	{ 0x0202, 0x0c },
	{ 0x0203, 0x62 },
	{ 0x0224, 0x01 },
	{ 0x0225, 0xf4 },
	{ 0x0204, 0x00 },
	{ 0x0205, 0x00 },
	{ 0x020e, 0x01 },
	{ 0x020f, 0x00 },
	{ 0x0216, 0x00 },
	{ 0x0217, 0x00 },
	{ 0x0226, 0x01 },
	{ 0x0227, 0x00 },
};

static const struct imx486_reg imx486_2016x1508_regs[] = {
	{ 0x0112, 0x0a },
	{ 0x0113, 0x0a },
	{ 0x0114, 0x03 },
	{ 0x0342, 0x08 },
	{ 0x0343, 0x30 },
	{ 0x0340, 0x0a },
	{ 0x0341, 0x6e },
	{ 0x0344, 0x00 },
	{ 0x0345, 0x00 },
	{ 0x0346, 0x00 },
	{ 0x0347, 0x00 },
	{ 0x0348, 0x0f },
	{ 0x0349, 0xbf },
	{ 0x034a, 0x0b },
	{ 0x034b, 0xc7 },
	{ 0x0220, 0x00 },
	{ 0x0222, 0x01 },
	{ 0x0900, 0x01 },
	{ 0x0901, 0x22 },
	{ 0x0902, 0x00 },
	{ 0x3130, 0x01 },
	{ 0x034c, 0x07 },
	{ 0x034d, 0xe0 },
	{ 0x034e, 0x05 },
	{ 0x034f, 0xe4 },
	{ 0x0301, 0x06 },
	{ 0x0303, 0x02 },
	{ 0x0305, 0x04 },
	{ 0x0306, 0x00 },
	{ 0x0307, 0x54 },
	{ 0x030b, 0x01 },
	{ 0x030d, 0x02 },
	{ 0x030e, 0x00 },
	{ 0x030f, 0x2a },
	{ 0x0310, 0x01 },
	{ 0x0700, 0x01 },
	{ 0x0701, 0x50 },
	{ 0x0820, 0x07 },
	{ 0x0821, 0xe0 },
	{ 0x3100, 0x06 },
	{ 0x7036, 0x02 },
	{ 0x704e, 0x02 },
	{ 0x0202, 0x0a },
	{ 0x0203, 0x64 },
	{ 0x0224, 0x01 },
	{ 0x0225, 0xf4 },
	{ 0x0204, 0x00 },
	{ 0x0205, 0x00 },
	{ 0x020e, 0x01 },
	{ 0x020f, 0x00 },
	{ 0x0216, 0x00 },
	{ 0x0217, 0x00 },
	{ 0x0226, 0x01 },
	{ 0x0227, 0x00 },
};

static const s64 link_freq_menu_items[] = {
	IMX486_LINK_FREQ_624MHZ,
	IMX486_LINK_FREQ_252MHZ,
};

static const char * const imx486_test_pattern_menu[] = {
	"Disabled",
	"Solid Color",
	"Color Bar",
};

static const struct imx486_mode supported_modes[] = {
	{
		.width = 4032,
		.height = 3016,
		.hts = 4192,
		.vts_def = 3180,
		.vts_min = 3180,
		.link_freq_index = 0,
		.pixel_rate = 499200000ULL,
		.reg_list = {
			.num_of_regs = ARRAY_SIZE(imx486_4032x3016_regs),
			.regs = imx486_4032x3016_regs,
		},
	},
	{
		.width = 2016,
		.height = 1508,
		.hts = 2096,
		.vts_def = 2670,
		.vts_min = 2670,
		.link_freq_index = 1,
		.pixel_rate = 201600000ULL,
		.reg_list = {
			.num_of_regs = ARRAY_SIZE(imx486_2016x1508_regs),
			.regs = imx486_2016x1508_regs,
		},
	},
};

static int imx486_write_reg(struct imx486 *sensor, u16 reg, u32 len, u32 val)
{
	struct i2c_client *client = v4l2_get_subdevdata(&sensor->sd);
	u8 buf[6];
	int ret;

	if (len > 4)
		return -EINVAL;

	put_unaligned_be16(reg, buf);
	put_unaligned_be32(val << (8 * (4 - len)), buf + 2);
	ret = i2c_master_send(client, buf, len + 2);
	if (ret != len + 2) {
		dev_err_ratelimited(&client->dev, "i2c write 0x%04x len=%u err=%d\n",
				    reg, len, ret);
		return ret < 0 ? ret : -EIO;
	}

	return 0;
}

static int imx486_read_reg(struct imx486 *sensor, u16 reg, u32 len, u32 *val)
{
	struct i2c_client *client = v4l2_get_subdevdata(&sensor->sd);
	struct i2c_msg msgs[2];
	u8 addr_buf[2];
	u8 data_buf[4] = { 0 };
	int ret;

	if (len > 4)
		return -EINVAL;

	put_unaligned_be16(reg, addr_buf);

	msgs[0].addr = client->addr;
	msgs[0].flags = 0;
	msgs[0].len = 2;
	msgs[0].buf = addr_buf;

	msgs[1].addr = client->addr;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = len;
	msgs[1].buf = &data_buf[4 - len];

	ret = i2c_transfer(client->adapter, msgs, 2);
	if (ret != 2) {
		dev_err(&client->dev, "i2c read 0x%04x len=%u err=%d\n",
			reg, len, ret);
		return ret < 0 ? ret : -EIO;
	}

	*val = get_unaligned_be32(data_buf);
	return 0;
}

static int imx486_write_regs(struct imx486 *sensor, const struct imx486_reg *regs, u32 len)
{
	u32 i;
	int ret;

	for (i = 0; i < len; i++) {
		ret = imx486_write_reg(sensor, regs[i].address, 1, regs[i].val);
		if (ret)
			return ret;
		if (regs[i].address == 0x0103)
			usleep_range(5000, 6000);
	}

	return 0;
}

static int imx486_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx486 *sensor = container_of(ctrl->handler, struct imx486, ctrl_handler);
	s64 max_exp;
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		max_exp = sensor->cur_mode->height + ctrl->val - IMX486_EXPOSURE_MAX_MARGIN;
		__v4l2_ctrl_modify_range(sensor->exposure,
					 sensor->exposure->minimum, max_exp,
					 sensor->exposure->step, max_exp);
	}

	if (!pm_runtime_get_if_in_use(sensor->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		ret = imx486_write_reg(sensor, IMX486_REG_ANALOG_GAIN, 2, ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = imx486_write_reg(sensor, IMX486_REG_EXPOSURE, 2, ctrl->val);
		break;
	case V4L2_CID_VBLANK:
		ret = imx486_write_reg(sensor, IMX486_REG_VTS, 2,
				       sensor->cur_mode->height + ctrl->val);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = imx486_write_reg(sensor, IMX486_REG_TEST_PATTERN, 2, ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(sensor->dev);
	return ret;
}

static const struct v4l2_ctrl_ops imx486_ctrl_ops = {
	.s_ctrl = imx486_set_ctrl,
};

static int imx486_init_controls(struct imx486 *sensor)
{
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl_handler *hdl = &sensor->ctrl_handler;
	s64 exp_max, hblank;
	int ret;

	ret = v4l2_ctrl_handler_init(hdl, 8);
	if (ret)
		return ret;

	hdl->lock = &sensor->mutex;
	sensor->link_freq = v4l2_ctrl_new_int_menu(hdl, &imx486_ctrl_ops,
						   V4L2_CID_LINK_FREQ,
						   ARRAY_SIZE(link_freq_menu_items) - 1,
						   0, link_freq_menu_items);
	if (sensor->link_freq)
		sensor->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	sensor->pixel_rate = v4l2_ctrl_new_std(hdl, &imx486_ctrl_ops,
					       V4L2_CID_PIXEL_RATE,
					       201600000ULL, 499200000ULL,
					       1, sensor->cur_mode->pixel_rate);
	sensor->vblank = v4l2_ctrl_new_std(hdl, &imx486_ctrl_ops,
					   V4L2_CID_VBLANK,
					   sensor->cur_mode->vts_min - sensor->cur_mode->height,
					   IMX486_VTS_MAX - sensor->cur_mode->height, 1,
					   sensor->cur_mode->vts_def - sensor->cur_mode->height);
	hblank = sensor->cur_mode->hts - sensor->cur_mode->width;
	sensor->hblank = v4l2_ctrl_new_std(hdl, &imx486_ctrl_ops,
					   V4L2_CID_HBLANK, hblank, hblank, 1, hblank);
	if (sensor->hblank)
		sensor->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	sensor->analogue_gain = v4l2_ctrl_new_std(hdl, &imx486_ctrl_ops,
						  V4L2_CID_ANALOGUE_GAIN,
						  IMX486_ANAL_GAIN_MIN,
						  IMX486_ANAL_GAIN_MAX,
						  IMX486_ANAL_GAIN_STEP,
						  IMX486_ANAL_GAIN_DEFAULT);
	exp_max = sensor->cur_mode->vts_def - IMX486_EXPOSURE_MAX_MARGIN;
	sensor->exposure = v4l2_ctrl_new_std(hdl, &imx486_ctrl_ops,
					     V4L2_CID_EXPOSURE,
					     IMX486_EXPOSURE_MIN, exp_max,
					     IMX486_EXPOSURE_STEP, exp_max / 2);
	v4l2_ctrl_new_std_menu_items(hdl, &imx486_ctrl_ops,
				     V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(imx486_test_pattern_menu) - 1,
				     0, 0, imx486_test_pattern_menu);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}

	ret = v4l2_fwnode_device_parse(sensor->dev, &props);
	if (ret) {
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}

	ret = v4l2_ctrl_new_fwnode_properties(hdl, &imx486_ctrl_ops, &props);
	if (ret) {
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}

	sensor->sd.ctrl_handler = hdl;
	return 0;
}

static void imx486_update_pad_format(const struct imx486_mode *mode,
				     struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	fmt->field = V4L2_FIELD_NONE;
}

static int imx486_start_streaming(struct imx486 *sensor)
{
	int ret;

	ret = imx486_write_regs(sensor, imx486_init_regs, ARRAY_SIZE(imx486_init_regs));
	if (ret)
		return ret;

	ret = imx486_write_regs(sensor, sensor->cur_mode->reg_list.regs,
				sensor->cur_mode->reg_list.num_of_regs);
	if (ret)
		return ret;

	ret = __v4l2_ctrl_handler_setup(&sensor->ctrl_handler);
	if (ret)
		return ret;

	return imx486_write_reg(sensor, IMX486_REG_MODE_SELECT, 1, IMX486_MODE_STREAMING);
}

static int imx486_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct imx486 *sensor = to_imx486(sd);
	int ret = 0;

	mutex_lock(&sensor->mutex);
	if (sensor->streaming == !!enable) {
		mutex_unlock(&sensor->mutex);
		return 0;
	}

	if (enable) {
		ret = pm_runtime_resume_and_get(sensor->dev);
		if (ret < 0)
			goto err_unlock;

		ret = imx486_start_streaming(sensor);
		if (ret) {
			imx486_write_reg(sensor, IMX486_REG_MODE_SELECT, 1, IMX486_MODE_STANDBY);
			pm_runtime_put(sensor->dev);
			goto err_unlock;
		}
	} else {
		imx486_write_reg(sensor, IMX486_REG_MODE_SELECT, 1, IMX486_MODE_STANDBY);
		pm_runtime_put(sensor->dev);
	}
	sensor->streaming = !!enable;

err_unlock:
	mutex_unlock(&sensor->mutex);
	return ret;
}

static int imx486_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx486 *sensor = to_imx486(sd);

	gpiod_set_value_cansleep(sensor->reset_gpio, 1);
	clk_disable_unprepare(sensor->xvclk);
	gpiod_set_value_cansleep(sensor->vana_gpio, 0);
	if (sensor->vaf_supply)
		regulator_disable(sensor->vaf_supply);
	regulator_bulk_disable(IMX486_NUM_SUPPLIES, sensor->supplies);
	return 0;
}

static int imx486_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx486 *sensor = to_imx486(sd);
	int ret;

	gpiod_set_value_cansleep(sensor->reset_gpio, 1);
	gpiod_set_value_cansleep(sensor->standby_gpio, 0);

	ret = regulator_bulk_enable(IMX486_NUM_SUPPLIES, sensor->supplies);
	if (ret)
		return ret;
	if (sensor->vaf_supply) {
		ret = regulator_enable(sensor->vaf_supply);
		if (ret)
			dev_warn(dev, "vaf enable failed: %d\n", ret);
	}

	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(sensor->vana_gpio, 1);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(sensor->reset_gpio, 0);
	usleep_range(5000, 6000);

	clk_set_rate(sensor->xvclk, IMX486_XVCLK_FREQ);
	ret = clk_prepare_enable(sensor->xvclk);
	if (ret < 0) {
		gpiod_set_value_cansleep(sensor->reset_gpio, 1);
		gpiod_set_value_cansleep(sensor->vana_gpio, 0);
		if (sensor->vaf_supply)
			regulator_disable(sensor->vaf_supply);
		regulator_bulk_disable(IMX486_NUM_SUPPLIES, sensor->supplies);
		return ret;
	}

	usleep_range(10000, 12000);
	return 0;
}

static int imx486_set_format(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *sd_state,
			     struct v4l2_subdev_format *fmt)
{
	struct imx486 *sensor = to_imx486(sd);
	const struct imx486_mode *mode;
	s32 vblank_def, hblank;

	mode = v4l2_find_nearest_size(supported_modes, ARRAY_SIZE(supported_modes),
				      width, height, fmt->format.width, fmt->format.height);

	mutex_lock(&sensor->mutex);
	imx486_update_pad_format(mode, &fmt->format);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		*v4l2_subdev_state_get_format(sd_state, fmt->pad) = fmt->format;
	} else {
		sensor->cur_mode = mode;
		__v4l2_ctrl_s_ctrl(sensor->link_freq, mode->link_freq_index);
		__v4l2_ctrl_s_ctrl_int64(sensor->pixel_rate, mode->pixel_rate);
		vblank_def = mode->vts_def - mode->height;
		__v4l2_ctrl_modify_range(sensor->vblank,
					 mode->vts_min - mode->height,
					 IMX486_VTS_MAX - mode->height, 1, vblank_def);
		__v4l2_ctrl_s_ctrl(sensor->vblank, vblank_def);
		hblank = mode->hts - mode->width;
		__v4l2_ctrl_modify_range(sensor->hblank, hblank, hblank, 1, hblank);
	}
	mutex_unlock(&sensor->mutex);
	return 0;
}

static int imx486_get_format(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *sd_state,
			     struct v4l2_subdev_format *fmt)
{
	struct imx486 *sensor = to_imx486(sd);

	mutex_lock(&sensor->mutex);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		fmt->format = *v4l2_subdev_state_get_format(sd_state, fmt->pad);
	else
		imx486_update_pad_format(sensor->cur_mode, &fmt->format);
	mutex_unlock(&sensor->mutex);
	return 0;
}

static int imx486_get_selection(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *state,
				struct v4l2_subdev_selection *sel)
{
	if (sel->which != V4L2_SUBDEV_FORMAT_ACTIVE)
		return -EINVAL;

	switch (sel->target) {
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
		sel->r.top = 0;
		sel->r.left = 0;
		sel->r.width = 4032;
		sel->r.height = 3016;
		return 0;
	}
	return -EINVAL;
}

static int imx486_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	return 0;
}

static int imx486_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(supported_modes))
		return -EINVAL;
	if (fse->code != MEDIA_BUS_FMT_SRGGB10_1X10)
		return -EINVAL;
	fse->min_width = supported_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = supported_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static int imx486_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct imx486 *sensor = to_imx486(sd);

	mutex_lock(&sensor->mutex);
	imx486_update_pad_format(&supported_modes[0],
				 v4l2_subdev_state_get_format(fh->state, 0));
	mutex_unlock(&sensor->mutex);
	return 0;
}

static const struct v4l2_subdev_video_ops imx486_video_ops = {
	.s_stream = imx486_set_stream,
};

static const struct v4l2_subdev_pad_ops imx486_pad_ops = {
	.set_fmt = imx486_set_format,
	.get_fmt = imx486_get_format,
	.get_selection = imx486_get_selection,
	.enum_mbus_code = imx486_enum_mbus_code,
	.enum_frame_size = imx486_enum_frame_size,
};

static const struct v4l2_subdev_ops imx486_subdev_ops = {
	.video = &imx486_video_ops,
	.pad = &imx486_pad_ops,
};

static const struct media_entity_operations imx486_subdev_entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

static const struct v4l2_subdev_internal_ops imx486_internal_ops = {
	.open = imx486_open,
};

static int imx486_identify_module(struct imx486 *sensor)
{
	u32 val = 0;
	int ret;

	ret = imx486_read_reg(sensor, IMX486_REG_CHIP_ID, 2, &val);
	if (ret)
		return ret;
	if (val != IMX486_CHIP_ID) {
		dev_err(sensor->dev, "imx486 chip id mismatch: 0x%04x != 0x%04x\n",
			val, IMX486_CHIP_ID);
		return -ENXIO;
	}
	dev_info(sensor->dev, "found Sony IMX486 sensor (id=0x%04x)\n", val);
	return 0;
}

static int imx486_get_hwcfg(struct imx486 *sensor)
{
	struct device *dev = sensor->dev;
	struct fwnode_handle *ep, *fwnode = dev_fwnode(dev);
	struct v4l2_fwnode_endpoint bus_cfg = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	unsigned int i;
	int ret;

	if (!fwnode)
		return -ENXIO;

	ep = fwnode_graph_get_endpoint_by_id(fwnode, 0, 0, FWNODE_GRAPH_ENDPOINT_NEXT);
	if (!ep)
		return -ENXIO;
	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus_cfg);
	fwnode_handle_put(ep);
	if (ret)
		return ret;

	if (bus_cfg.bus.mipi_csi2.num_data_lanes != IMX486_DATA_LANES) {
		dev_err(dev, "unsupported lanes %u\n", bus_cfg.bus.mipi_csi2.num_data_lanes);
		ret = -EINVAL;
		goto out_free;
	}

	sensor->xvclk = devm_v4l2_sensor_clk_get(dev, NULL);
	if (IS_ERR(sensor->xvclk)) {
		ret = dev_err_probe(dev, PTR_ERR(sensor->xvclk), "failed to get xvclk\n");
		goto out_free;
	}

	sensor->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(sensor->reset_gpio)) {
		ret = PTR_ERR(sensor->reset_gpio);
		goto out_free;
	}
	sensor->standby_gpio = devm_gpiod_get_optional(dev, "standby", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->standby_gpio)) {
		ret = PTR_ERR(sensor->standby_gpio);
		goto out_free;
	}
	sensor->vana_gpio = devm_gpiod_get_optional(dev, "vana", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->vana_gpio)) {
		ret = PTR_ERR(sensor->vana_gpio);
		goto out_free;
	}

	for (i = 0; i < IMX486_NUM_SUPPLIES; i++)
		sensor->supplies[i].supply = imx486_supply_names[i];
	ret = devm_regulator_bulk_get(dev, IMX486_NUM_SUPPLIES, sensor->supplies);
	if (ret)
		goto out_free;

	sensor->vaf_supply = devm_regulator_get_optional(dev, "vaf");
	if (IS_ERR(sensor->vaf_supply)) {
		if (PTR_ERR(sensor->vaf_supply) == -ENODEV)
			sensor->vaf_supply = NULL;
		else {
			ret = PTR_ERR(sensor->vaf_supply);
			goto out_free;
		}
	}

out_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);
	return ret;
}

static void imx486_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx486 *sensor = to_imx486(sd);

	v4l2_async_unregister_subdev(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
	pm_runtime_disable(sensor->dev);
	if (!pm_runtime_status_suspended(sensor->dev))
		imx486_power_off(sensor->dev);
	pm_runtime_set_suspended(sensor->dev);
	mutex_destroy(&sensor->mutex);
}

static int imx486_probe(struct i2c_client *client)
{
	struct imx486 *sensor;
	int ret;

	sensor = devm_kzalloc(&client->dev, sizeof(*sensor), GFP_KERNEL);
	if (!sensor)
		return -ENOMEM;

	sensor->dev = &client->dev;
	ret = imx486_get_hwcfg(sensor);
	if (ret)
		return ret;

	v4l2_i2c_subdev_init(&sensor->sd, client, &imx486_subdev_ops);
	ret = imx486_power_on(sensor->dev);
	if (ret)
		return ret;

	ret = imx486_identify_module(sensor);
	if (ret)
		goto err_power_off;

	mutex_init(&sensor->mutex);
	sensor->cur_mode = &supported_modes[0];
	ret = imx486_init_controls(sensor);
	if (ret)
		goto err_mutex;

	sensor->sd.internal_ops = &imx486_internal_ops;
	sensor->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	sensor->sd.entity.ops = &imx486_subdev_entity_ops;
	sensor->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	sensor->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&sensor->sd.entity, 1, &sensor->pad);
	if (ret)
		goto err_ctrls;

	ret = v4l2_async_register_subdev_sensor(&sensor->sd);
	if (ret < 0)
		goto err_entity;

	pm_runtime_set_active(sensor->dev);
	pm_runtime_enable(sensor->dev);
	pm_runtime_idle(sensor->dev);
	return 0;

err_entity:
	media_entity_cleanup(&sensor->sd.entity);
err_ctrls:
	v4l2_ctrl_handler_free(sensor->sd.ctrl_handler);
err_mutex:
	mutex_destroy(&sensor->mutex);
err_power_off:
	imx486_power_off(sensor->dev);
	return ret;
}

static const struct dev_pm_ops imx486_pm_ops = {
	SET_RUNTIME_PM_OPS(imx486_power_off, imx486_power_on, NULL)
};

static const struct of_device_id imx486_of_match[] = {
	{ .compatible = "sony,imx486" },
	{ }
};
MODULE_DEVICE_TABLE(of, imx486_of_match);

static struct i2c_driver imx486_i2c_driver = {
	.driver = {
		.name = "imx486",
		.pm = &imx486_pm_ops,
		.of_match_table = imx486_of_match,
	},
	.probe = imx486_probe,
	.remove = imx486_remove,
};
module_i2c_driver(imx486_i2c_driver);

MODULE_DESCRIPTION("Sony IMX486 sensor driver");
MODULE_LICENSE("GPL v2");
