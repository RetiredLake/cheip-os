// SPDX-License-Identifier: GPL-2.0-only
/*
 * SiliconFile SR544: a 5 Mpx raw Bayer sensor (10 bit) over two MIPI CSI-2
 * lanes. The rear camera of the Galaxy Tab A 9.7 (SM-T550, SM-P550).
 *
 * Its setup at power on and its modes are Samsung's register lists, which
 * only exist in Samsung's closed camera library: they are not in this
 * driver but loaded as firmware, sr544.bin, which sr544-regs.py takes from
 * the owner's copy of that library. What the driver itself knows (the
 * registers for streaming, exposure and gain, and the timing of each mode)
 * comes from the same library's description of the sensor:
 *   stream 0x0118 (0x0100 on), group hold 0x0046 (0x0100 held);
 *   chip id 0x0f16; frame length 0x0006 (lines), line length 0x0008;
 *   exposure 0x0004 (lines, at most frame length - 8);
 *   analog gain 0x003a, one byte: 16 x gain - 16, gain 1 to 16;
 *   digital gains 0x0508, 0x050a, 0x050c, 0x050e (8.8, 0x0100 is 1);
 *   pixel clock 6.64 x MCLK, line length 2880 in every mode.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#define SR544_REG_MODE		0x0118
#define SR544_MODE_STREAMING	0x0100
#define SR544_REG_ORIENTATION	0x0000
#define SR544_REG_HOLD		0x0046
#define SR544_REG_ID		0x0f16
#define SR544_REG_VTS		0x0006
#define SR544_REG_EXPOSURE	0x0004
#define SR544_REG_AGAIN		0x003a
#define SR544_REG_DGAIN		0x0508	/* four of them, 0x0508 to 0x050e */
#define SR544_PAUSE		0xffff

#define SR544_NATIVE_W		2592
#define SR544_NATIVE_H		1944
#define SR544_HTS		2880
#define SR544_VTS_MAX		0xffff
#define SR544_EXPOSURE_MARGIN	8
#define SR544_EXPOSURE_MIN	4
/* the analog gain control is 16 x gain: 16 is 1, 256 is 16 */
#define SR544_AGAIN_MIN		16
#define SR544_AGAIN_MAX		256
#define SR544_DGAIN_MIN		0x0100
#define SR544_DGAIN_MAX		0x0fff
/* pixel clock and link: 172.786 MHz and 440 MHz at Samsung's 26.022 MHz */
#define SR544_PCLK_MUL		166
#define SR544_PCLK_DIV		25
#define SR544_LINK_MUL		440000000ULL
#define SR544_LINK_DIV		26022000
#define SR544_LANES		2
/* "BG10" in the library's stream description */
#define SR544_CODE		MEDIA_BUS_FMT_SBGGR10_1X10
#define SR544_FIRMWARE		"sr544.bin"

static const char * const sr544_supply_names[] = {
	"vddio",	/* 1.8 V: always on, on this tablet */
	"dvdd",		/* core, on first */
	"avdd",		/* 2.8 V */
};
#define SR544_NUM_SUPPLIES ARRAY_SIZE(sr544_supply_names)

struct sr544_reg {
	u16 reg;
	u16 val;
};

struct sr544_list {
	const struct sr544_reg *regs;
	unsigned int n;
};

struct sr544_mode {
	u32 width;
	u32 height;
	u32 vts;		/* frame length at full speed */
	struct v4l2_rect crop;	/* the part of the array it reads */
};

static const struct sr544_mode sr544_modes[] = {
	{ 2592, 1944, 1984, { 0, 0, 2592, 1944 } },
	{ 2592, 1458, 1984, { 0, 243, 2592, 1458 } },
	{ 648, 488, 504, { 0, 0, 2592, 1944 } },	/* 4 x 4 */
};
#define SR544_NUM_MODES ARRAY_SIZE(sr544_modes)

struct sr544 {
	struct device *dev;
	struct i2c_client *client;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct clk *mclk;
	struct gpio_desc *reset;	/* active: held in reset */
	struct gpio_desc *enable;	/* active: running (the STBY pin) */
	struct regulator_bulk_data supplies[SR544_NUM_SUPPLIES];
	struct sr544_list setup;
	struct sr544_list lists[SR544_NUM_MODES];	/* n 0: no such mode */
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	s64 link_freq[1];
	bool streaming;
};

static inline struct sr544 *to_sr544(struct v4l2_subdev *sd)
{
	return container_of(sd, struct sr544, sd);
}

static int sr544_send(struct sr544 *sr, const u8 *buf, int len)
{
	int ret, tries;

	for (tries = 0; tries < 3; tries++) {
		ret = i2c_master_send(sr->client, buf, len);
		if (ret == len)
			return 0;
		usleep_range(1000, 1500);
	}
	dev_err(sr->dev, "write 0x%04x failed: %d\n", get_unaligned_be16(buf), ret);
	return ret < 0 ? ret : -EIO;
}

static int sr544_write(struct sr544 *sr, u16 reg, u16 val)
{
	u8 buf[4];

	put_unaligned_be16(reg, buf);
	put_unaligned_be16(val, buf + 2);
	return sr544_send(sr, buf, 4);
}

static int sr544_write8(struct sr544 *sr, u16 reg, u8 val)
{
	u8 buf[3];

	put_unaligned_be16(reg, buf);
	buf[2] = val;
	return sr544_send(sr, buf, 3);
}

static int sr544_read(struct sr544 *sr, u16 reg, u16 *val)
{
	u8 addr[2], data[2];
	struct i2c_msg msgs[2] = {
		{ .addr = sr->client->addr, .len = 2, .buf = addr },
		{ .addr = sr->client->addr, .flags = I2C_M_RD, .len = 2, .buf = data },
	};
	int ret;

	put_unaligned_be16(reg, addr);
	ret = i2c_transfer(sr->client->adapter, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;
	*val = get_unaligned_be16(data);
	return 0;
}

static int sr544_write_list(struct sr544 *sr, const struct sr544_list *list)
{
	unsigned int i;
	int ret;

	for (i = 0; i < list->n; i++) {
		if (list->regs[i].reg == SR544_PAUSE) {
			msleep(list->regs[i].val);
			continue;
		}
		ret = sr544_write(sr, list->regs[i].reg, list->regs[i].val);
		if (ret)
			return ret;
	}
	return 0;
}

static int sr544_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct sr544 *sr = to_sr544(sd);
	unsigned int i;
	int ret;

	/* Samsung's order: core, analog, STBY, MCLK, then out of reset */
	gpiod_set_value_cansleep(sr->enable, 0);
	gpiod_set_value_cansleep(sr->reset, 1);
	for (i = 0; i < SR544_NUM_SUPPLIES; i++) {
		ret = regulator_enable(sr->supplies[i].consumer);
		if (ret) {
			dev_err(dev, "%s supply: %d\n", sr->supplies[i].supply, ret);
			goto off;
		}
		usleep_range(5000, 6000);
	}
	gpiod_set_value_cansleep(sr->enable, 1);
	usleep_range(1000, 1500);
	ret = clk_prepare_enable(sr->mclk);
	if (ret) {
		dev_err(dev, "clock: %d\n", ret);
		goto off;
	}
	msleep(10);
	gpiod_set_value_cansleep(sr->reset, 0);
	usleep_range(5000, 6000);
	return 0;

off:
	gpiod_set_value_cansleep(sr->enable, 0);
	while (i--)
		regulator_disable(sr->supplies[i].consumer);
	return ret;
}

static int sr544_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct sr544 *sr = to_sr544(sd);
	int i;

	gpiod_set_value_cansleep(sr->reset, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(sr->mclk);
	gpiod_set_value_cansleep(sr->enable, 0);
	for (i = SR544_NUM_SUPPLIES - 1; i >= 0; i--)
		regulator_disable(sr->supplies[i].consumer);
	return 0;
}

static int sr544_mode_index(struct sr544 *sr, u32 width, u32 height)
{
	unsigned int i, best = 0;
	u64 dist, best_dist = U64_MAX;

	/* the nearest mode the firmware has a list for */
	for (i = 0; i < SR544_NUM_MODES; i++) {
		if (!sr->lists[i].n)
			continue;
		dist = abs((s64)sr544_modes[i].width - width) +
		       abs((s64)sr544_modes[i].height - height);
		if (dist < best_dist) {
			best_dist = dist;
			best = i;
		}
	}
	return best;
}

static void sr544_fill_fmt(const struct sr544_mode *mode,
			   struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = SR544_CODE;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_601;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static const struct sr544_mode *sr544_active_mode(struct sr544 *sr,
						  struct v4l2_subdev_state *state)
{
	const struct v4l2_mbus_framefmt *fmt =
		v4l2_subdev_state_get_format(state, 0);

	return &sr544_modes[sr544_mode_index(sr, fmt->width, fmt->height)];
}

static int sr544_start(struct sr544 *sr, struct v4l2_subdev_state *state)
{
	const struct v4l2_mbus_framefmt *fmt =
		v4l2_subdev_state_get_format(state, 0);
	int ret;

	ret = sr544_write_list(sr, &sr->setup);
	if (ret)
		return ret;
	ret = sr544_write_list(sr, &sr->lists[sr544_mode_index(sr, fmt->width,
								fmt->height)]);
	if (ret)
		return ret;
	ret = __v4l2_ctrl_handler_setup(&sr->ctrls);
	if (ret)
		return ret;
	/* Samsung's start: the orientation register cleared, then streaming */
	ret = sr544_write(sr, SR544_REG_ORIENTATION, 0);
	if (ret)
		return ret;
	return sr544_write(sr, SR544_REG_MODE, SR544_MODE_STREAMING);
}

static int sr544_s_stream(struct v4l2_subdev *sd, int on)
{
	struct sr544 *sr = to_sr544(sd);
	struct v4l2_subdev_state *state;
	int ret = 0;

	state = v4l2_subdev_lock_and_get_active_state(sd);
	if (on == sr->streaming)
		goto unlock;
	if (on) {
		ret = pm_runtime_resume_and_get(sr->dev);
		if (ret)
			goto unlock;
		sr->streaming = true;	/* the controls write from here on */
		ret = sr544_start(sr, state);
		if (ret) {
			sr->streaming = false;
			pm_runtime_put(sr->dev);
			goto unlock;
		}
	} else {
		sr544_write(sr, SR544_REG_MODE, 0);
		sr->streaming = false;
		pm_runtime_mark_last_busy(sr->dev);
		pm_runtime_put_autosuspend(sr->dev);
	}
unlock:
	v4l2_subdev_unlock_state(state);
	return ret;
}

static int sr544_enum_mbus_code(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *state,
				struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;
	code->code = SR544_CODE;
	return 0;
}

static int sr544_enum_frame_size(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_frame_size_enum *fse)
{
	struct sr544 *sr = to_sr544(sd);
	unsigned int i, n = 0;

	if (fse->code != SR544_CODE)
		return -EINVAL;
	for (i = 0; i < SR544_NUM_MODES; i++) {
		if (!sr->lists[i].n)
			continue;
		if (n++ == fse->index) {
			fse->min_width = fse->max_width = sr544_modes[i].width;
			fse->min_height = fse->max_height = sr544_modes[i].height;
			return 0;
		}
	}
	return -EINVAL;
}

static void sr544_update_ranges(struct sr544 *sr, const struct sr544_mode *mode)
{
	u32 vblank = mode->vts - mode->height;

	/* the state lock is the control lock */
	__v4l2_ctrl_modify_range(sr->hblank, SR544_HTS - mode->width,
				 SR544_HTS - mode->width, 1,
				 SR544_HTS - mode->width);
	__v4l2_ctrl_modify_range(sr->vblank, vblank,
				 SR544_VTS_MAX - mode->height, 1, vblank);
	__v4l2_ctrl_s_ctrl(sr->vblank, vblank);
}

static int sr544_set_fmt(struct v4l2_subdev *sd,
			 struct v4l2_subdev_state *state,
			 struct v4l2_subdev_format *format)
{
	struct sr544 *sr = to_sr544(sd);
	const struct sr544_mode *mode;

	if (format->which == V4L2_SUBDEV_FORMAT_ACTIVE && sr->streaming)
		return -EBUSY;
	mode = &sr544_modes[sr544_mode_index(sr, format->format.width,
					     format->format.height)];
	sr544_fill_fmt(mode, &format->format);
	*v4l2_subdev_state_get_format(state, 0) = format->format;
	if (format->which == V4L2_SUBDEV_FORMAT_ACTIVE)
		sr544_update_ranges(sr, mode);
	return 0;
}

static int sr544_get_selection(struct v4l2_subdev *sd,
			       struct v4l2_subdev_state *state,
			       struct v4l2_subdev_selection *sel)
{
	struct sr544 *sr = to_sr544(sd);

	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
		sel->r = sr544_active_mode(sr, state)->crop;
		return 0;
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r.left = 0;
		sel->r.top = 0;
		sel->r.width = SR544_NATIVE_W;
		sel->r.height = SR544_NATIVE_H;
		return 0;
	}
	return -EINVAL;
}

static int sr544_init_state(struct v4l2_subdev *sd,
			    struct v4l2_subdev_state *state)
{
	struct sr544 *sr = to_sr544(sd);

	sr544_fill_fmt(&sr544_modes[sr544_mode_index(sr, SR544_NATIVE_W,
						     SR544_NATIVE_H)],
		       v4l2_subdev_state_get_format(state, 0));
	return 0;
}

static int sr544_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct sr544 *sr = container_of(ctrl->handler, struct sr544, ctrls);
	struct v4l2_subdev_state *state =
		v4l2_subdev_get_locked_active_state(&sr->sd);
	const struct v4l2_mbus_framefmt *fmt =
		v4l2_subdev_state_get_format(state, 0);
	int ret = 0, i;

	if (ctrl->id == V4L2_CID_VBLANK) {
		s64 max = fmt->height + ctrl->val - SR544_EXPOSURE_MARGIN;

		__v4l2_ctrl_modify_range(sr->exposure, SR544_EXPOSURE_MIN, max,
					 1, max);
	}
	/* written while streaming, and all of them at stream start */
	if (!sr->streaming)
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		ret = sr544_write(sr, SR544_REG_VTS, fmt->height + ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = sr544_write(sr, SR544_REG_EXPOSURE, ctrl->val);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = sr544_write8(sr, SR544_REG_AGAIN, ctrl->val - SR544_AGAIN_MIN);
		break;
	case V4L2_CID_DIGITAL_GAIN:
		for (i = 0; i < 4 && !ret; i++)
			ret = sr544_write(sr, SR544_REG_DGAIN + 2 * i, ctrl->val);
		break;
	}
	return ret;
}

static const struct v4l2_ctrl_ops sr544_ctrl_ops = {
	.s_ctrl = sr544_s_ctrl,
};

static const struct v4l2_subdev_video_ops sr544_video_ops = {
	.s_stream = sr544_s_stream,
};

static const struct v4l2_subdev_pad_ops sr544_pad_ops = {
	.enum_mbus_code = sr544_enum_mbus_code,
	.enum_frame_size = sr544_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = sr544_set_fmt,
	.get_selection = sr544_get_selection,
};

static const struct v4l2_subdev_ops sr544_subdev_ops = {
	.video = &sr544_video_ops,
	.pad = &sr544_pad_ops,
};

static const struct v4l2_subdev_internal_ops sr544_internal_ops = {
	.init_state = sr544_init_state,
};

static int sr544_init_controls(struct sr544 *sr)
{
	const struct sr544_mode *mode =
		&sr544_modes[sr544_mode_index(sr, SR544_NATIVE_W, SR544_NATIVE_H)];
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl_handler *hdl = &sr->ctrls;
	const struct v4l2_ctrl_ops *ops = &sr544_ctrl_ops;
	u64 pclk = div_u64((u64)clk_get_rate(sr->mclk) * SR544_PCLK_MUL,
			   SR544_PCLK_DIV);
	u32 vblank = mode->vts - mode->height;
	struct v4l2_ctrl *ctrl;
	int ret;

	ret = v4l2_fwnode_device_parse(sr->dev, &props);
	if (ret)
		return ret;
	v4l2_ctrl_handler_init(hdl, 10);
	ctrl = v4l2_ctrl_new_int_menu(hdl, NULL, V4L2_CID_LINK_FREQ, 0, 0,
				      sr->link_freq);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_PIXEL_RATE, pclk, pclk, 1, pclk);
	sr->hblank = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_HBLANK,
				       SR544_HTS - mode->width,
				       SR544_HTS - mode->width, 1,
				       SR544_HTS - mode->width);
	if (sr->hblank)
		sr->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	sr->vblank = v4l2_ctrl_new_std(hdl, ops, V4L2_CID_VBLANK, vblank,
				       SR544_VTS_MAX - mode->height, 1, vblank);
	sr->exposure = v4l2_ctrl_new_std(hdl, ops, V4L2_CID_EXPOSURE,
					 SR544_EXPOSURE_MIN,
					 mode->vts - SR544_EXPOSURE_MARGIN, 1,
					 mode->vts - SR544_EXPOSURE_MARGIN);
	v4l2_ctrl_new_std(hdl, ops, V4L2_CID_ANALOGUE_GAIN, SR544_AGAIN_MIN,
			  SR544_AGAIN_MAX, 1, SR544_AGAIN_MIN);
	v4l2_ctrl_new_std(hdl, ops, V4L2_CID_DIGITAL_GAIN, SR544_DGAIN_MIN,
			  SR544_DGAIN_MAX, 1, SR544_DGAIN_MIN);
	v4l2_ctrl_new_fwnode_properties(hdl, ops, &props);
	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	sr->sd.ctrl_handler = hdl;
	return 0;
}

static int sr544_parse_endpoint(struct sr544 *sr)
{
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *node;
	int ret;

	node = fwnode_graph_get_next_endpoint(dev_fwnode(sr->dev), NULL);
	if (!node)
		return dev_err_probe(sr->dev, -EINVAL, "no endpoint\n");
	ret = v4l2_fwnode_endpoint_parse(node, &ep);
	fwnode_handle_put(node);
	if (ret)
		return dev_err_probe(sr->dev, ret, "endpoint\n");
	if (ep.bus.mipi_csi2.num_data_lanes != SR544_LANES)
		return dev_err_probe(sr->dev, -EINVAL, "two data lanes, not %u\n",
				     ep.bus.mipi_csi2.num_data_lanes);
	return 0;
}

/* sr544.bin, from sr544-regs.py: the setup, then a list for each mode */
static int sr544_load_lists(struct sr544 *sr)
{
	const struct firmware *fw;
	unsigned int nlists, i, j, n, found = 0;
	size_t at = 12;
	int ret;

	ret = request_firmware(&fw, SR544_FIRMWARE, sr->dev);
	if (ret)
		return dev_err_probe(sr->dev, ret,
				     "no %s: make it with sr544-regs.py\n",
				     SR544_FIRMWARE);
	ret = -EINVAL;
	if (fw->size < at || memcmp(fw->data, "SR544RL\x01", 8))
		goto bad;
	nlists = get_unaligned_le16(fw->data + 8);
	for (i = 0; i < nlists; i++) {
		struct sr544_list *list = NULL;
		struct sr544_reg *regs;
		u16 w, h;

		if (fw->size - at < 8)
			goto bad;
		w = get_unaligned_le16(fw->data + at);
		h = get_unaligned_le16(fw->data + at + 2);
		n = get_unaligned_le32(fw->data + at + 4);
		at += 8;
		if (!n || n > 8192 || fw->size - at < 4 * (size_t)n)
			goto bad;
		if (!w && !h) {
			list = &sr->setup;
		} else {
			for (j = 0; j < SR544_NUM_MODES; j++)
				if (sr544_modes[j].width == w && sr544_modes[j].height == h)
					list = &sr->lists[j];
			if (!list)
				dev_warn(sr->dev, "no mode %ux%u: list not used\n", w, h);
			else
				found++;
		}
		if (list) {
			regs = devm_kcalloc(sr->dev, n, sizeof(*regs), GFP_KERNEL);
			if (!regs) {
				ret = -ENOMEM;
				goto out;
			}
			for (j = 0; j < n; j++) {
				regs[j].reg = get_unaligned_le16(fw->data + at + 4 * j);
				regs[j].val = get_unaligned_le16(fw->data + at + 4 * j + 2);
			}
			list->regs = regs;
			list->n = n;
		}
		at += 4 * (size_t)n;
	}
	if (!sr->setup.n || !found)
		goto bad;
	ret = 0;
	goto out;
bad:
	dev_err(sr->dev, "%s is not a list of SR544 registers\n", SR544_FIRMWARE);
out:
	release_firmware(fw);
	return ret;
}

static int sr544_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	unsigned long rate;
	struct sr544 *sr;
	unsigned int i;
	u16 id;
	int ret;

	sr = devm_kzalloc(dev, sizeof(*sr), GFP_KERNEL);
	if (!sr)
		return -ENOMEM;
	sr->dev = dev;
	sr->client = client;
	v4l2_i2c_subdev_init(&sr->sd, client, &sr544_subdev_ops);
	sr->sd.internal_ops = &sr544_internal_ops;

	ret = sr544_parse_endpoint(sr);
	if (ret)
		return ret;
	sr->mclk = devm_clk_get(dev, NULL);
	if (IS_ERR(sr->mclk))
		return dev_err_probe(dev, PTR_ERR(sr->mclk), "clock\n");
	rate = clk_get_rate(sr->mclk);
	sr->link_freq[0] = div_u64((u64)rate * SR544_LINK_MUL, SR544_LINK_DIV);
	sr->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(sr->reset))
		return dev_err_probe(dev, PTR_ERR(sr->reset), "reset gpio\n");
	sr->enable = devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(sr->enable))
		return dev_err_probe(dev, PTR_ERR(sr->enable), "enable gpio\n");
	for (i = 0; i < SR544_NUM_SUPPLIES; i++)
		sr->supplies[i].supply = sr544_supply_names[i];
	ret = devm_regulator_bulk_get(dev, SR544_NUM_SUPPLIES, sr->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "supplies\n");
	ret = sr544_load_lists(sr);
	if (ret)
		return ret;

	ret = sr544_power_on(dev);
	if (ret)
		return ret;
	ret = sr544_read(sr, SR544_REG_ID, &id);
	if (ret) {
		ret = dev_err_probe(dev, ret, "no answer at 0x%02x\n", client->addr);
		goto power_off;
	}
	dev_info(dev, "SR544 (id 0x%04x), MCLK %lu Hz, link %lld Hz\n", id, rate,
		 sr->link_freq[0]);

	ret = sr544_init_controls(sr);
	if (ret)
		goto power_off;
	sr->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	sr->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	sr->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&sr->sd.entity, 1, &sr->pad);
	if (ret)
		goto free_ctrls;
	sr->sd.state_lock = sr->ctrls.lock;
	ret = v4l2_subdev_init_finalize(&sr->sd);
	if (ret)
		goto cleanup_entity;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_set_autosuspend_delay(dev, 1000);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_idle(dev);

	ret = v4l2_async_register_subdev_sensor(&sr->sd);
	if (ret)
		goto pm_disable;
	return 0;

pm_disable:
	pm_runtime_disable(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(&sr->sd);
cleanup_entity:
	media_entity_cleanup(&sr->sd.entity);
free_ctrls:
	v4l2_ctrl_handler_free(&sr->ctrls);
power_off:
	sr544_power_off(dev);
	return ret;
}

static void sr544_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct sr544 *sr = to_sr544(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&sr->ctrls);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		sr544_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
}

static DEFINE_RUNTIME_DEV_PM_OPS(sr544_pm_ops, sr544_power_off,
				 sr544_power_on, NULL);

static const struct of_device_id sr544_of_match[] = {
	{ .compatible = "siliconfile,sr544" },
	{ }
};
MODULE_DEVICE_TABLE(of, sr544_of_match);

static struct i2c_driver sr544_driver = {
	.driver = {
		.name = "sr544",
		.of_match_table = sr544_of_match,
		.pm = pm_ptr(&sr544_pm_ops),
	},
	.probe = sr544_probe,
	.remove = sr544_remove,
};
module_i2c_driver(sr544_driver);

MODULE_DESCRIPTION("SiliconFile SR544 camera (Galaxy Tab A rear camera)");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(SR544_FIRMWARE);
