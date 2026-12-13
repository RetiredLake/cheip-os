// SPDX-License-Identifier: GPL-2.0-only
/*
 * SiliconFile SR200PC20M: a 2 Mpx camera with its own image processor,
 * YUV 4:2:2 out over one MIPI CSI-2 lane. The front camera of the Galaxy
 * Tab A 9.7 (SM-T550, SM-P550).
 *
 * The sensor is driven only by Samsung's register lists for the Tab A (see
 * sr200pc20_regs.h): the whole setup at stream start, then the list of the
 * mode (800x600 preview, 1600x1200 still). Exposure, white balance and
 * focus are the sensor's own.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#include "sr200pc20_regs.h"

#define SR200PC20_REG_PAGE	0x03
#define SR200PC20_REG_ID	0x04
/* 0xb4 on the Tab A's SR200PC20M, 0x92 on earlier SR200PC20 */
#define SR200PC20M_CHIP_ID	0xb4
#define SR200PC20_CHIP_ID	0x92
/* the pixel array: 800x600 is all of it, binned */
#define SR200PC20_NATIVE_W	1600
#define SR200PC20_NATIVE_H	1200
#define SR200PC20_PAUSE		0xff
/* "00: CrYCbY, 01: CbYCrY" (page 0x10, register 0x10): the lists set 01 */
#define SR200PC20_CODE		MEDIA_BUS_FMT_UYVY8_1X16

static const char * const sr200pc20_supply_names[] = {
	"vddio",	/* 1.8 V, on first */
	"avdd",		/* 2.8 V */
	"dvdd",		/* core */
};
#define SR200PC20_NUM_SUPPLIES ARRAY_SIZE(sr200pc20_supply_names)

struct sr200pc20_mode {
	u32 width;
	u32 height;
	/* nominal blanking at the pixel rate (= MCLK): about 15 fps at
	 * 800x600, 7.5 at 1600x1200 (the sensor slows down in low light) */
	u32 hblank;
	u32 vblank;
	const struct sr200pc20_reg *regs[2];	/* 50 Hz, 60 Hz */
	unsigned int nregs[2];
};

static const struct sr200pc20_mode sr200pc20_modes[] = {
	{
		.width = 800, .height = 600, .hblank = 800, .vblank = 395,
		.regs = { sr200pc20_800x600_50hz, sr200pc20_800x600_60hz },
		.nregs = { ARRAY_SIZE(sr200pc20_800x600_50hz),
			   ARRAY_SIZE(sr200pc20_800x600_60hz) },
	},
	{
		.width = 1600, .height = 1200, .hblank = 400, .vblank = 392,
		.regs = { sr200pc20_1600x1200, sr200pc20_1600x1200 },
		.nregs = { ARRAY_SIZE(sr200pc20_1600x1200),
			   ARRAY_SIZE(sr200pc20_1600x1200) },
	},
};

struct sr200pc20 {
	struct device *dev;
	struct i2c_client *client;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct clk *mclk;
	struct gpio_desc *reset;	/* active: held in reset */
	struct gpio_desc *enable;	/* active: running (the STBY pin) */
	struct regulator_bulk_data supplies[SR200PC20_NUM_SUPPLIES];
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *flicker;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	s64 link_freq[1];
	bool streaming;
};

static inline struct sr200pc20 *to_sr200pc20(struct v4l2_subdev *sd)
{
	return container_of(sd, struct sr200pc20, sd);
}

static int sr200pc20_write(struct sr200pc20 *sr, u8 reg, u8 val)
{
	int ret, tries;

	for (tries = 0; tries < 3; tries++) {
		ret = i2c_smbus_write_byte_data(sr->client, reg, val);
		if (!ret)
			return 0;
		usleep_range(1000, 1500);
	}
	dev_err(sr->dev, "write 0x%02x = 0x%02x failed: %d\n", reg, val, ret);
	return ret;
}

static int sr200pc20_write_list(struct sr200pc20 *sr,
				const struct sr200pc20_reg *regs,
				unsigned int n)
{
	unsigned int i;
	int ret;

	for (i = 0; i < n; i++) {
		if (regs[i].reg == SR200PC20_PAUSE) {
			if (regs[i].val)
				msleep(regs[i].val * 10);
			continue;
		}
		ret = sr200pc20_write(sr, regs[i].reg, regs[i].val);
		if (ret)
			return ret;
	}
	return 0;
}

static int sr200pc20_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct sr200pc20 *sr = to_sr200pc20(sd);
	unsigned int i;
	int ret;

	gpiod_set_value_cansleep(sr->enable, 0);
	gpiod_set_value_cansleep(sr->reset, 1);
	/* one after the other: I/O, analog, core */
	for (i = 0; i < SR200PC20_NUM_SUPPLIES; i++) {
		ret = regulator_enable(sr->supplies[i].consumer);
		if (ret) {
			dev_err(dev, "%s supply: %d\n", sr->supplies[i].supply, ret);
			goto off;
		}
		usleep_range(1000, 1500);
	}
	ret = clk_prepare_enable(sr->mclk);
	if (ret) {
		dev_err(dev, "clock: %d\n", ret);
		goto off;
	}
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(sr->enable, 1);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(sr->reset, 0);
	msleep(20);
	return 0;

off:
	while (i--)
		regulator_disable(sr->supplies[i].consumer);
	return ret;
}

static int sr200pc20_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct sr200pc20 *sr = to_sr200pc20(sd);
	int i;

	gpiod_set_value_cansleep(sr->reset, 1);
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(sr->enable, 0);
	clk_disable_unprepare(sr->mclk);
	for (i = SR200PC20_NUM_SUPPLIES - 1; i >= 0; i--)
		regulator_disable(sr->supplies[i].consumer);
	return 0;
}

static const struct sr200pc20_mode *
sr200pc20_find_mode(u32 width, u32 height)
{
	return v4l2_find_nearest_size(sr200pc20_modes,
				      ARRAY_SIZE(sr200pc20_modes),
				      width, height, width, height);
}

static void sr200pc20_fill_fmt(const struct sr200pc20_mode *mode,
			       struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = SR200PC20_CODE;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_SRGB;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_601;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_SRGB;
}

static int sr200pc20_start(struct sr200pc20 *sr,
			   struct v4l2_subdev_state *state)
{
	const struct v4l2_mbus_framefmt *fmt =
		v4l2_subdev_state_get_format(state, 0);
	const struct sr200pc20_mode *mode =
		sr200pc20_find_mode(fmt->width, fmt->height);
	int hz = sr->flicker->val == V4L2_CID_POWER_LINE_FREQUENCY_50HZ ? 0 : 1;
	int ret;

	ret = sr200pc20_write_list(sr, hz ? sr200pc20_init_60hz : sr200pc20_init_50hz,
				   hz ? ARRAY_SIZE(sr200pc20_init_60hz) :
					ARRAY_SIZE(sr200pc20_init_50hz));
	if (ret)
		return ret;
	return sr200pc20_write_list(sr, mode->regs[hz], mode->nregs[hz]);
}

static int sr200pc20_s_stream(struct v4l2_subdev *sd, int on)
{
	struct sr200pc20 *sr = to_sr200pc20(sd);
	struct v4l2_subdev_state *state;
	int ret = 0;

	state = v4l2_subdev_lock_and_get_active_state(sd);
	if (on == sr->streaming)
		goto unlock;
	if (on) {
		ret = pm_runtime_resume_and_get(sr->dev);
		if (ret)
			goto unlock;
		ret = sr200pc20_start(sr, state);
		if (ret) {
			pm_runtime_put(sr->dev);
			goto unlock;
		}
	} else {
		sr200pc20_write_list(sr, sr200pc20_stop, ARRAY_SIZE(sr200pc20_stop));
		pm_runtime_mark_last_busy(sr->dev);
		pm_runtime_put_autosuspend(sr->dev);
	}
	sr->streaming = on;
unlock:
	v4l2_subdev_unlock_state(state);
	return ret;
}

static int sr200pc20_enum_mbus_code(struct v4l2_subdev *sd,
				    struct v4l2_subdev_state *state,
				    struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;
	code->code = SR200PC20_CODE;
	return 0;
}

static int sr200pc20_enum_frame_size(struct v4l2_subdev *sd,
				     struct v4l2_subdev_state *state,
				     struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->code != SR200PC20_CODE ||
	    fse->index >= ARRAY_SIZE(sr200pc20_modes))
		return -EINVAL;
	fse->min_width = fse->max_width = sr200pc20_modes[fse->index].width;
	fse->min_height = fse->max_height = sr200pc20_modes[fse->index].height;
	return 0;
}

static int sr200pc20_set_fmt(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *state,
			     struct v4l2_subdev_format *format)
{
	struct sr200pc20 *sr = to_sr200pc20(sd);
	const struct sr200pc20_mode *mode;

	if (format->which == V4L2_SUBDEV_FORMAT_ACTIVE && sr->streaming)
		return -EBUSY;
	mode = sr200pc20_find_mode(format->format.width, format->format.height);
	sr200pc20_fill_fmt(mode, &format->format);
	*v4l2_subdev_state_get_format(state, 0) = format->format;
	if (format->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		/* the state lock is the control lock */
		__v4l2_ctrl_modify_range(sr->hblank, mode->hblank, mode->hblank,
					 1, mode->hblank);
		__v4l2_ctrl_modify_range(sr->vblank, mode->vblank, mode->vblank,
					 1, mode->vblank);
	}
	return 0;
}

/* no cropping: every mode reads the whole array (800x600 binned) */
static int sr200pc20_get_selection(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state,
				   struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r.left = 0;
		sel->r.top = 0;
		sel->r.width = SR200PC20_NATIVE_W;
		sel->r.height = SR200PC20_NATIVE_H;
		return 0;
	}
	return -EINVAL;
}

static int sr200pc20_init_state(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *state)
{
	sr200pc20_fill_fmt(&sr200pc20_modes[0],
			   v4l2_subdev_state_get_format(state, 0));
	return 0;
}

static int sr200pc20_s_ctrl(struct v4l2_ctrl *ctrl)
{
	/* the power line frequency is applied at the next stream start */
	return 0;
}

static const struct v4l2_ctrl_ops sr200pc20_ctrl_ops = {
	.s_ctrl = sr200pc20_s_ctrl,
};

static const struct v4l2_subdev_video_ops sr200pc20_video_ops = {
	.s_stream = sr200pc20_s_stream,
};

static const struct v4l2_subdev_pad_ops sr200pc20_pad_ops = {
	.enum_mbus_code = sr200pc20_enum_mbus_code,
	.enum_frame_size = sr200pc20_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = sr200pc20_set_fmt,
	.get_selection = sr200pc20_get_selection,
};

static const struct v4l2_subdev_ops sr200pc20_subdev_ops = {
	.video = &sr200pc20_video_ops,
	.pad = &sr200pc20_pad_ops,
};

static const struct v4l2_subdev_internal_ops sr200pc20_internal_ops = {
	.init_state = sr200pc20_init_state,
};

static int sr200pc20_init_controls(struct sr200pc20 *sr)
{
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl_handler *hdl = &sr->ctrls;
	struct v4l2_ctrl *ctrl;
	int ret;

	ret = v4l2_fwnode_device_parse(sr->dev, &props);
	if (ret)
		return ret;
	v4l2_ctrl_handler_init(hdl, 7);
	/* one byte per pixel clock on one lane, the clock doubled by the PLL:
	 * the link runs at 8 x MCLK, the pixel rate (16 bit) is MCLK */
	ctrl = v4l2_ctrl_new_int_menu(hdl, NULL, V4L2_CID_LINK_FREQ, 0, 0,
				      sr->link_freq);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_PIXEL_RATE, 1, INT_MAX, 1,
			  clk_get_rate(sr->mclk));
	/* read only: libcamera reads the frame timing from them */
	sr->hblank = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_HBLANK,
				       sr200pc20_modes[0].hblank,
				       sr200pc20_modes[0].hblank, 1,
				       sr200pc20_modes[0].hblank);
	sr->vblank = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_VBLANK,
				       sr200pc20_modes[0].vblank,
				       sr200pc20_modes[0].vblank, 1,
				       sr200pc20_modes[0].vblank);
	if (sr->hblank)
		sr->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	if (sr->vblank)
		sr->vblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	sr->flicker = v4l2_ctrl_new_std_menu(hdl, &sr200pc20_ctrl_ops,
				V4L2_CID_POWER_LINE_FREQUENCY,
				V4L2_CID_POWER_LINE_FREQUENCY_60HZ,
				BIT(V4L2_CID_POWER_LINE_FREQUENCY_DISABLED) |
				BIT(V4L2_CID_POWER_LINE_FREQUENCY_AUTO),
				V4L2_CID_POWER_LINE_FREQUENCY_60HZ);
	v4l2_ctrl_new_fwnode_properties(hdl, &sr200pc20_ctrl_ops, &props);
	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	sr->sd.ctrl_handler = hdl;
	return 0;
}

static int sr200pc20_parse_endpoint(struct sr200pc20 *sr)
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
	if (ep.bus.mipi_csi2.num_data_lanes != 1)
		return dev_err_probe(sr->dev, -EINVAL,
				     "one data lane, not %u\n",
				     ep.bus.mipi_csi2.num_data_lanes);
	return 0;
}

static int sr200pc20_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct sr200pc20 *sr;
	unsigned int i;
	int id, ret;

	sr = devm_kzalloc(dev, sizeof(*sr), GFP_KERNEL);
	if (!sr)
		return -ENOMEM;
	sr->dev = dev;
	sr->client = client;
	v4l2_i2c_subdev_init(&sr->sd, client, &sr200pc20_subdev_ops);
	sr->sd.internal_ops = &sr200pc20_internal_ops;

	ret = sr200pc20_parse_endpoint(sr);
	if (ret)
		return ret;
	sr->mclk = devm_clk_get(dev, NULL);
	if (IS_ERR(sr->mclk))
		return dev_err_probe(dev, PTR_ERR(sr->mclk), "clock\n");
	sr->link_freq[0] = (s64)clk_get_rate(sr->mclk) * 8;
	sr->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(sr->reset))
		return dev_err_probe(dev, PTR_ERR(sr->reset), "reset gpio\n");
	sr->enable = devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(sr->enable))
		return dev_err_probe(dev, PTR_ERR(sr->enable), "enable gpio\n");
	for (i = 0; i < SR200PC20_NUM_SUPPLIES; i++)
		sr->supplies[i].supply = sr200pc20_supply_names[i];
	ret = devm_regulator_bulk_get(dev, SR200PC20_NUM_SUPPLIES, sr->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "supplies\n");

	ret = sr200pc20_power_on(dev);
	if (ret)
		return ret;
	ret = sr200pc20_write(sr, SR200PC20_REG_PAGE, 0x00);
	id = ret ? ret : i2c_smbus_read_byte_data(client, SR200PC20_REG_ID);
	if (id < 0) {
		ret = dev_err_probe(dev, id, "no answer at 0x%02x\n", client->addr);
		goto power_off;
	}
	if (id != SR200PC20M_CHIP_ID && id != SR200PC20_CHIP_ID)
		dev_warn(dev, "unknown chip id 0x%02x\n", id);
	dev_info(dev, "SR200PC20 (id 0x%02x), MCLK %lu Hz\n", id, clk_get_rate(sr->mclk));

	ret = sr200pc20_init_controls(sr);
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
	sr200pc20_power_off(dev);
	return ret;
}

static void sr200pc20_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct sr200pc20 *sr = to_sr200pc20(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&sr->ctrls);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		sr200pc20_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
}

static DEFINE_RUNTIME_DEV_PM_OPS(sr200pc20_pm_ops, sr200pc20_power_off,
				 sr200pc20_power_on, NULL);

static const struct of_device_id sr200pc20_of_match[] = {
	{ .compatible = "siliconfile,sr200pc20" },
	{ }
};
MODULE_DEVICE_TABLE(of, sr200pc20_of_match);

static struct i2c_driver sr200pc20_driver = {
	.driver = {
		.name = "sr200pc20",
		.of_match_table = sr200pc20_of_match,
		.pm = pm_ptr(&sr200pc20_pm_ops),
	},
	.probe = sr200pc20_probe,
	.remove = sr200pc20_remove,
};
module_i2c_driver(sr200pc20_driver);

MODULE_DESCRIPTION("SiliconFile SR200PC20 camera (Galaxy Tab A front camera)");
MODULE_LICENSE("GPL");
