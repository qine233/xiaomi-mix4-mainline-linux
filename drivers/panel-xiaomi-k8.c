// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi MIX 4 (odin) K8_42_02_0A 1080x2400 DSC command-mode AMOLED panel.
 *
 * Panel timing and init sequence come from the vendor DTB node
 * qcom,mdss_dsi_k8_42_02_0a_dsc_cmd (timing@0, 60 Hz).  DSC: 1080x12 slices,
 * 10 bpc input, 8 bpp, block prediction, 1:1 topology on DSI0.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_crtc.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

#include <video/mipi_display.h>

struct k8_dsi_cmd {
	u8 len;
	u8 wait_ms;
	u8 data[44];
};

#include "panel-xiaomi-k8-cmds.h"

#define K8_NUM_SUPPLIES 3

struct k8_panel {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_connector *connector;
	struct regulator_bulk_data supplies[K8_NUM_SUPPLIES];
	struct gpio_desc *reset_gpio;
	struct backlight_device *backlight;
};

static inline struct k8_panel *to_k8_panel(struct drm_panel *panel)
{
	return container_of(panel, struct k8_panel, panel);
}

static int k8_power_on(struct k8_panel *ctx)
{
	int i, ret;

	for (i = 0; i < K8_NUM_SUPPLIES; i++) {
		ret = regulator_enable(ctx->supplies[i].consumer);
		if (ret) {
			dev_err(ctx->panel.dev, "failed to enable %s: %d\n",
				ctx->supplies[i].supply, ret);
			while (--i >= 0)
				regulator_disable(ctx->supplies[i].consumer);
			return ret;
		}
		/* Vendor supply entries use 2 ms post-on-sleep. */
		usleep_range(2000, 2100);
	}
	return 0;
}

static void k8_power_off(struct k8_panel *ctx)
{
	int i;

	for (i = K8_NUM_SUPPLIES - 1; i >= 0; i--) {
		usleep_range(2000, 2100);
		regulator_disable(ctx->supplies[i].consumer);
	}
}

/* Vendor qcom,mdss-dsi-reset-sequence = <0 10 1 10 0 1 1 10> (ms). */
static void k8_reset(struct k8_panel *ctx)
{
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(10000, 11000);
}

/*
 * Vendor on-command stream uses DCS long writes (0x39) for every init
 * command, including the two-byte "reg, value" commands.  The generic
 * mipi_dsi_dcs_write_buffer() helper turns a 2-byte transfer into a 0x15
 * short-write-with-parameter packet, which does not match the vendor wire
 * format, so issue the raw 0x39 message directly through the DSI host.
 */
static int k8_dcs_long_write(struct mipi_dsi_device *dsi, const u8 *data, size_t len)
{
	struct mipi_dsi_msg msg = {
		.channel = dsi->channel,
		.type = MIPI_DSI_DCS_LONG_WRITE,
		.tx_len = len,
		.tx_buf = data,
	};
	ssize_t ret;

	if (dsi->mode_flags & MIPI_DSI_MODE_LPM)
		msg.flags |= MIPI_DSI_MSG_USE_LPM;

	ret = dsi->host->ops->transfer(dsi->host, &msg);
	return ret < 0 ? ret : 0;
}

static unsigned int k8_get_target_vrefresh(struct k8_panel *ctx)
{
	struct drm_connector *conn = ctx->connector;
	unsigned int vrefresh = 120;

	if (conn && conn->state && conn->state->crtc &&
	    conn->state->crtc->state) {
		unsigned int r = drm_mode_vrefresh(&conn->state->crtc->state->adjusted_mode);

		if (r == 60 || r == 90 || r == 120)
			vrefresh = r;
	}
	return vrefresh;
}

static int k8_send_init_cmds(struct k8_panel *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	unsigned int vrefresh = k8_get_target_vrefresh(ctx);
	u8 bf_val = 0x03;	/* 120 Hz default (timing@2) */
	u8 f2_val = 0x03;
	size_t i;
	int ret;

	if (vrefresh == 60) {
		bf_val = 0x02;
		f2_val = 0x01;
	} else if (vrefresh == 90) {
		bf_val = 0x05;
		f2_val = 0x02;
	}

	dev_info(&dsi->dev, "init: target refresh=%u Hz (bf=0x%02x, 2f=0x%02x)\n",
		 vrefresh, bf_val, f2_val);

	for (i = 0; i < ARRAY_SIZE(k8_init_cmds); i++) {
		const struct k8_dsi_cmd *cmd = &k8_init_cmds[i];
		u8 buf[2];
		const u8 *tx = cmd->data;

		/*
		 * Vendor on-commands for 60/90/120 Hz are byte-identical
		 * except for cmds 12 (0xbf) and 13 (0x2f) selecting the
		 * panel refresh rate.
		 */
		if (i == 12 && cmd->len == 2 && cmd->data[0] == 0xbf) {
			buf[0] = 0xbf;
			buf[1] = bf_val;
			tx = buf;
		} else if (i == 13 && cmd->len == 2 && cmd->data[0] == 0x2f) {
			buf[0] = 0x2f;
			buf[1] = f2_val;
			tx = buf;
		}

		ret = k8_dcs_long_write(dsi, tx, cmd->len);
		if (ret) {
			dev_err(&dsi->dev, "init cmd %zu (0x%02x) failed: %d\n",
				i, tx[0], ret);
			return ret;
		}
		if (cmd->wait_ms)
			msleep(cmd->wait_ms);
	}
	return 0;
}

static int k8_dcs_short_write(struct mipi_dsi_device *dsi, u8 cmd)
{
	ssize_t ret = mipi_dsi_dcs_write_buffer(dsi, &cmd, 1);

	return ret < 0 ? ret : 0;
}

static int k8_prepare(struct drm_panel *panel)
{
	struct k8_panel *ctx = to_k8_panel(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	int ret;

	ret = k8_power_on(ctx);
	if (ret)
		return ret;

	k8_reset(ctx);

	/* Vendor sends the whole init sequence in LP mode. */
	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	dev_info(&dsi->dev, "prepare: power on + reset done, sending %zu init cmds\n",
		 ARRAY_SIZE(k8_init_cmds));
	ret = k8_send_init_cmds(ctx);
	if (ret) {
		dev_err(&dsi->dev, "prepare: init cmds failed: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset_gpio, 0);
		k8_power_off(ctx);
		return ret;
	}

	ret = mipi_dsi_compression_mode(dsi, true);
	dev_info(&dsi->dev, "prepare: init cmds sent, compression_mode ret=%d\n",
		 ret);
	return 0;
}

static int k8_enable(struct drm_panel *panel)
{
	struct k8_panel *ctx = to_k8_panel(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct drm_dsc_picture_parameter_set pps;
	int ret;

	if (!dsi->dsc) {
		dev_err(&dsi->dev, "DSC not configured\n");
		return -ENODEV;
	}

	dev_info(&dsi->dev,
		 "enable: dsc %ux%u slice_count=%u bpc=%u bpp=%u chunk=%u xmit=%u dec=%u linebuf=%u rc_max_qp0=%u\n",
		 dsi->dsc->slice_width, dsi->dsc->slice_height,
		 dsi->dsc->slice_count, dsi->dsc->bits_per_component,
		 dsi->dsc->bits_per_pixel >> 4, dsi->dsc->slice_chunk_size,
		 dsi->dsc->initial_xmit_delay, dsi->dsc->initial_dec_delay,
		 dsi->dsc->line_buf_depth,
		 dsi->dsc->rc_range_params[0].range_max_qp);

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	drm_dsc_pps_payload_pack(&pps, dsi->dsc);
	dev_info(&dsi->dev, "enable: pps %*ph\n", 16, &pps);
	ret = mipi_dsi_picture_parameter_set(dsi, &pps);
	if (ret) {
		dev_err(&dsi->dev, "failed to send PPS: %d\n", ret);
		return ret;
	}

	ret = k8_dcs_short_write(dsi, MIPI_DCS_EXIT_SLEEP_MODE);
	if (ret) {
		dev_err(&dsi->dev, "failed to exit sleep: %d\n", ret);
		return ret;
	}
	usleep_range(80000, 81000);	/* vendor wait = 80 ms */

	ret = k8_dcs_short_write(dsi, MIPI_DCS_SET_DISPLAY_ON);
	if (ret) {
		dev_err(&dsi->dev, "failed to set display on: %d\n", ret);
		return ret;
	}
	usleep_range(20000, 21000);

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	dev_info(&dsi->dev, "enable: PPS + sleep-out + display-on succeeded\n");
	return 0;
}

static int k8_disable(struct drm_panel *panel)
{
	struct k8_panel *ctx = to_k8_panel(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	int ret;

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	ret = k8_dcs_short_write(dsi, MIPI_DCS_SET_DISPLAY_OFF);
	if (ret)
		dev_err(&dsi->dev, "failed to set display off: %d\n", ret);
	msleep(100);		/* vendor off-command wait = 100 ms */
	ret = k8_dcs_short_write(dsi, MIPI_DCS_ENTER_SLEEP_MODE);
	if (ret)
		dev_err(&dsi->dev, "failed to enter sleep: %d\n", ret);
	msleep(120);
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	return 0;
}

static int k8_unprepare(struct drm_panel *panel)
{
	struct k8_panel *ctx = to_k8_panel(panel);

	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	k8_power_off(ctx);
	return 0;
}

/*
 * Vendor timings for qcom,mdss_dsi_k8_42_02_0a_dsc_cmd:
 *   timing@2 (120 Hz): 1150 x 3554, clock 490452 kHz (preferred)
 *   timing@1 ( 90 Hz): 1150 x 4738, clock 490383 kHz
 *   timing@0 ( 60 Hz): 1150 x 7106, clock 490314 kHz
 * All three share the same 1.1 GHz DSI clock rate and 1080x12 DSC config.
 */
static const struct drm_display_mode k8_modes[] = {
	{ /* 120 Hz (timing@2) */
		.clock = 490452,
		.hdisplay = 1080,
		.hsync_start = 1080 + 40,
		.hsync_end = 1080 + 40 + 10,
		.htotal = 1080 + 40 + 10 + 20,
		.vdisplay = 2400,
		.vsync_start = 2400 + 652,
		.vsync_end = 2400 + 652 + 2,
		.vtotal = 2400 + 652 + 2 + 500,
		.width_mm = 695,
		.height_mm = 1545,
		.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
	},
	{ /* 90 Hz (timing@1) */
		.clock = 490383,
		.hdisplay = 1080,
		.hsync_start = 1080 + 40,
		.hsync_end = 1080 + 40 + 10,
		.htotal = 1080 + 40 + 10 + 20,
		.vdisplay = 2400,
		.vsync_start = 2400 + 1336,
		.vsync_end = 2400 + 1336 + 2,
		.vtotal = 2400 + 1336 + 2 + 1000,
		.width_mm = 695,
		.height_mm = 1545,
		.type = DRM_MODE_TYPE_DRIVER,
	},
	{ /* 60 Hz (timing@0) */
		.clock = 490314,
		.hdisplay = 1080,
		.hsync_start = 1080 + 40,
		.hsync_end = 1080 + 40 + 10,
		.htotal = 1080 + 40 + 10 + 20,
		.vdisplay = 2400,
		.vsync_start = 2400 + 2704,
		.vsync_end = 2400 + 2704 + 2,
		.vtotal = 2400 + 2704 + 2 + 2000,
		.width_mm = 695,
		.height_mm = 1545,
		.type = DRM_MODE_TYPE_DRIVER,
	},
};

static int k8_get_modes(struct drm_panel *panel,
			struct drm_connector *connector)
{
	struct k8_panel *ctx = to_k8_panel(panel);
	int count = 0;
	size_t i;

	ctx->connector = connector;

	for (i = 0; i < ARRAY_SIZE(k8_modes); i++) {
		struct drm_display_mode *mode;

		mode = drm_mode_duplicate(connector->dev, &k8_modes[i]);
		if (!mode)
			return -ENOMEM;

		drm_mode_set_name(mode);
		drm_mode_probed_add(connector, mode);
		count++;
	}

	connector->display_info.width_mm = k8_modes[0].width_mm;
	connector->display_info.height_mm = k8_modes[0].height_mm;
	return count;
}

static const struct drm_panel_funcs k8_panel_funcs = {
	.prepare = k8_prepare,
	.unprepare = k8_unprepare,
	.enable = k8_enable,
	.disable = k8_disable,
	.get_modes = k8_get_modes,
};

static int k8_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);
	u16 brightness = backlight_get_brightness(bl);

	return mipi_dsi_dcs_set_display_brightness_large(dsi, brightness);
}

static const struct backlight_ops k8_bl_ops = {
	.update_status = k8_bl_update_status,
};

static struct backlight_device *k8_create_backlight(struct k8_panel *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 4095,
		.max_brightness = 4095,
	};

	return devm_backlight_device_register(dev, dev_name(dev), dev, dsi,
					      &k8_bl_ops, &props);
}

static int k8_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct k8_panel *ctx;
	struct drm_dsc_config *dsc;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct k8_panel, panel,
				   &k8_panel_funcs, DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	dsc = devm_kzalloc(dev, sizeof(*dsc), GFP_KERNEL);
	if (!dsc)
		return -ENOMEM;

	dsc->dsc_version_major = 0x1;
	dsc->dsc_version_minor = 0x1;
	dsc->slice_height = 12;
	dsc->slice_width = 1080;
	dsc->slice_count = 1;
	dsc->bits_per_component = 10;
	dsc->bits_per_pixel = 8 << 4;
	dsc->block_pred_enable = true;
	dsi->dsc = dsc;

	ctx->supplies[0].supply = "vddio";
	ctx->supplies[1].supply = "vddd";
	ctx->supplies[2].supply = "avdd";
	ret = devm_regulator_bulk_get(dev, K8_NUM_SUPPLIES, ctx->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get regulators\n");

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "failed to get reset gpio\n");

	ctx->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	/* Vendor DTB sets qcom,mdss-dsi-bpp = <24> (RGB888) with DSC bpc 10. */
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_LPM | MIPI_DSI_CLOCK_NON_CONTINUOUS;
	ctx->panel.prepare_prev_first = true;
	dev_info(dev, "probe: K8 panel %ux%u DSC slice %ux%u count=%u bpc=%u bpp=%u\n",
		 k8_modes[0].hdisplay, k8_modes[0].vdisplay, dsc->slice_width,
		 dsc->slice_height, dsc->slice_count, dsc->bits_per_component,
		 dsc->bits_per_pixel >> 4);

	ctx->backlight = k8_create_backlight(ctx);
	if (IS_ERR(ctx->backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->backlight),
				     "failed to create backlight\n");
	ctx->panel.backlight = ctx->backlight;

	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		dev_err(dev, "failed to attach to DSI host: %d\n", ret);
		drm_panel_remove(&ctx->panel);
	}

	return ret;
}

static void k8_remove(struct mipi_dsi_device *dsi)
{
	struct k8_panel *ctx = mipi_dsi_get_drvdata(dsi);
	int ret;

	ret = mipi_dsi_detach(dsi);
	if (ret < 0)
		dev_err(&dsi->dev, "failed to detach from DSI host: %d\n", ret);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id k8_of_match[] = {
	{ .compatible = "xiaomi,odin-k8" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, k8_of_match);

static struct mipi_dsi_driver k8_driver = {
	.probe = k8_probe,
	.remove = k8_remove,
	.driver = {
		.name = "panel-xiaomi-k8",
		.of_match_table = k8_of_match,
	},
};
module_mipi_dsi_driver(k8_driver);

MODULE_DESCRIPTION("Xiaomi MIX 4 (odin) K8 1080x2400 DSC DSI panel");
MODULE_LICENSE("GPL");
