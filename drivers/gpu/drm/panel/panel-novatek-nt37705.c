// SPDX-License-Identifier: GPL-2.0-only
/*
 * Novatek NT37705 AMOLED DSI panels: the CSOT 1080x2400 panel of the Motorola
 * Edge 40 Pro, DSI command mode with DSC 1.1 (10 bpc, 8 bpp, 540x12 slices).
 *
 * The init sequence is the vendor's on-command from
 * qcom,mdss_dsi_mot_csot_nt37705_667_curve_1080x2400_dsc_cmd_v1. Its five
 * timings (48, 60, 90, 120 and 165 Hz) share the porches and the link rate
 * and differ only in 0x2f (frame rate) and page 8's 0xe0.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/regulator/consumer.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_atomic.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

#include <video/mipi_display.h>

/* Vendor brightness range (qcom,mdss-dsi-bl-min/max-level). */
#define NT37705_BL_MAX	0x3ffc

struct nt37705_panel {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_dsc_config dsc;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data *supplies;
	struct drm_connector *connector;
};

/* timing@0..4: hfp 32, hpw 16, hbp 32; vfp 12, vpw 4, vbp 4. */
#define NT37705_MODE(hz)							\
	.clock = (1080 + 32 + 16 + 32) * (2400 + 12 + 4 + 4) * (hz) / 1000, \
	.hdisplay = 1080,						\
	.hsync_start = 1080 + 32,					\
	.hsync_end = 1080 + 32 + 16,					\
	.htotal = 1080 + 32 + 16 + 32,					\
	.vdisplay = 2400,						\
	.vsync_start = 2400 + 12,					\
	.vsync_end = 2400 + 12 + 4,					\
	.vtotal = 2400 + 12 + 4 + 4,					\
	.width_mm = 69,							\
	.height_mm = 154,						\
	.type = DRM_MODE_TYPE_DRIVER

static const struct nt37705_rate {
	struct drm_display_mode mode;
	u8 rate;	/* DCS 0x2f */
	u8 e0;		/* page 8, 0xe0 */
} nt37705_rates[] = {
	{ { NT37705_MODE(120) }, 0x02, 0x41 },	/* timing@1 */
	{ { NT37705_MODE(165) }, 0x03, 0x41 },	/* timing@4 */
	{ { NT37705_MODE(90) }, 0x04, 0x00 },	/* timing@2 */
	{ { NT37705_MODE(60) }, 0x01, 0x00 },	/* timing@0 */
	{ { NT37705_MODE(48) }, 0x05, 0x00 },	/* timing@3 */
};

/* Vendor order: vddio (L12B 1.8 V), vdd (L11B 1.2 V), vci (L13B 3.0 V). */
static const struct regulator_bulk_data nt37705_panel_supplies[] = {
	{ .supply = "vddio" },
	{ .supply = "vdd" },
	{ .supply = "vci" },
};

static inline struct nt37705_panel *to_nt37705_panel(struct drm_panel *panel)
{
	return container_of(panel, struct nt37705_panel, panel);
}

/* qcom,mdss-dsi-reset-sequence = <0 12 1 1 0 1 1 13> (level, ms). */
static void nt37705_panel_reset(struct nt37705_panel *ctx)
{
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(12000, 13000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(13000, 14000);
}

static void nt37705_panel_on(struct mipi_dsi_multi_context *dsi_ctx,
			  const struct nt37705_rate *r)
{
	dsi_ctx->dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xba, 0x00, 0x6a, 0x00, 0x10,
				     0x09, 0xb0, 0x10);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x07);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xba, 0x00, 0x6a, 0x00, 0x10,
				     0x00, 0x20, 0x10);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x0e);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xba, 0x00, 0x4c, 0x00, 0x10,
				     0x00, 0x2c, 0x10);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xbb, 0x00, 0x6a, 0x00, 0x10,
				     0x00, 0x20, 0x70);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xc1, 0x00, 0x6a, 0x00, 0x6a,
				     0x00, 0x4c, 0x00, 0x6a, 0x00, 0x6a);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x08);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe0, 0x41, 0x73, 0x73, 0x73,
				     0x83);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe1, 0x00, 0x5c, 0xc4, 0xe8,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0xe8, 0x10, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe2, 0x41, 0x8d, 0x73, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x7c, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe3, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe4, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe5, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xe6, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x07);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x37);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xb7, 0x08, 0x08, 0x08);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x01);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xc0, 0x20);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x08);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xea, 0x22, 0x00, 0x00, 0x02,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x08);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x21);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xea, 0x00, 0x00, 0x00, 0x00,
				     0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x83);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x02);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xfe, 0x03);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x08);
	mipi_dsi_dcs_write_buffer_multi(dsi_ctx, (u8[]){ 0xe0, r->e0 }, 2);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x81);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x1e);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xfb, 0x0f);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x01);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x05);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xc5, 0x15, 0x15, 0x15);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x81);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x19);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xfb, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x80);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x2d);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xfc, 0x44);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x80);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x1a);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf4, 0x55);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x83);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x12);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xfe, 0x41);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x80);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x18);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf4, 0x30);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x80);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x19);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf2, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xff, 0xaa, 0x55, 0xa5, 0x80);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x31);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf8, 0x01, 0x09);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x15);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf8, 0x01, 0x5e);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x17, 0x10);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x2a, 0x00, 0x00, 0x04, 0x37);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x2b, 0x00, 0x00, 0x09, 0x5f);
	mipi_dsi_dcs_write_buffer_multi(dsi_ctx, (u8[]){ 0x2f, r->rate }, 2);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x5f, 0x80);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x35, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x51, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x04);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x51, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x53, 0x20);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x90, 0x03, 0x03);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x91, 0xab, 0x28, 0x00, 0x0c,
				     0xd2, 0x00, 0x02, 0x25, 0x01, 0x14, 0x00, 0x07, 0x09, 0x75,
				     0x08, 0x7a, 0x10, 0xf0);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x01);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x6f, 0x02);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xc7, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x26, 0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0x1f, 0x40);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xf0, 0x55, 0xaa, 0x52, 0x08,
				     0x00);
	mipi_dsi_dcs_write_seq_multi(dsi_ctx, 0xb2, 0x01, 0x60);

	mipi_dsi_dcs_exit_sleep_mode_multi(dsi_ctx);
	mipi_dsi_msleep(dsi_ctx, 100);
	mipi_dsi_dcs_set_display_on_multi(dsi_ctx);
}

static int nt37705_panel_off(struct nt37705_panel *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = dsi };

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 120);

	return dsi_ctx.accum_err;
}

/* The rate of the mode being set, as panel-novatek-nt37706 finds it. */
static const struct nt37705_rate *nt37705_panel_rate(struct nt37705_panel *ctx)
{
	struct drm_connector *connector = ctx->connector;
	struct drm_crtc_state *crtc_state;
	int i;

	if (!connector || !connector->state || !connector->state->crtc)
		return &nt37705_rates[0];

	crtc_state = connector->state->crtc->state;
	for (i = 0; i < ARRAY_SIZE(nt37705_rates); i++)
		if (drm_mode_match(&crtc_state->mode, &nt37705_rates[i].mode,
				   DRM_MODE_MATCH_TIMINGS | DRM_MODE_MATCH_CLOCK))
			return &nt37705_rates[i];

	return &nt37705_rates[0];
}

static int nt37705_panel_prepare(struct drm_panel *panel)
{
	struct nt37705_panel *ctx = to_nt37705_panel(panel);
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };
	struct drm_dsc_picture_parameter_set pps;
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(nt37705_panel_supplies),
				    ctx->supplies);
	if (ret < 0)
		return ret;

	nt37705_panel_reset(ctx);
	nt37705_panel_on(&dsi_ctx, nt37705_panel_rate(ctx));
	drm_dsc_pps_payload_pack(&pps, &ctx->dsc);
	mipi_dsi_picture_parameter_set_multi(&dsi_ctx, &pps);
	mipi_dsi_compression_mode_multi(&dsi_ctx, true);
	if (dsi_ctx.accum_err) {
		ret = dsi_ctx.accum_err;
		goto err;
	}

	return 0;

err:
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(nt37705_panel_supplies), ctx->supplies);
	return ret;
}

static int nt37705_panel_unprepare(struct drm_panel *panel)
{
	struct nt37705_panel *ctx = to_nt37705_panel(panel);
	int ret;

	ret = nt37705_panel_off(ctx);
	if (ret < 0)
		dev_err(&ctx->dsi->dev, "Failed to turn the panel off: %d\n", ret);

	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(nt37705_panel_supplies), ctx->supplies);

	return 0;
}

static int nt37705_panel_get_modes(struct drm_panel *panel,
				struct drm_connector *connector)
{
	struct nt37705_panel *ctx = to_nt37705_panel(panel);
	int i;

	for (i = 0; i < ARRAY_SIZE(nt37705_rates); i++) {
		struct drm_display_mode *mode;

		mode = drm_mode_duplicate(connector->dev, &nt37705_rates[i].mode);
		if (!mode)
			return -ENOMEM;
		drm_mode_set_name(mode);
		if (i == 0)
			mode->type |= DRM_MODE_TYPE_PREFERRED;
		drm_mode_probed_add(connector, mode);
	}

	connector->display_info.width_mm = nt37705_rates[0].mode.width_mm;
	connector->display_info.height_mm = nt37705_rates[0].mode.height_mm;
	ctx->connector = connector;

	return ARRAY_SIZE(nt37705_rates);
}

static const struct drm_panel_funcs nt37705_panel_funcs = {
	.prepare = nt37705_panel_prepare,
	.unprepare = nt37705_panel_unprepare,
	.get_modes = nt37705_panel_get_modes,
};

/*
 * Big-endian DBV (qcom,mdss-dsi-bl-inverted-dbv), written to both 0x51
 * registers as the init sequence does (qcom,mdss-dsi-bl-double-write).
 */
static int nt37705_panel_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = dsi };
	u16 brightness = backlight_get_brightness(bl);
	u8 hi = brightness >> 8, lo = brightness & 0xff;

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_write_var_seq_multi(&dsi_ctx, MIPI_DCS_SET_DISPLAY_BRIGHTNESS, hi, lo);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x6f, 0x04);
	mipi_dsi_dcs_write_var_seq_multi(&dsi_ctx, MIPI_DCS_SET_DISPLAY_BRIGHTNESS, hi, lo);

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	return dsi_ctx.accum_err;
}

static const struct backlight_ops nt37705_panel_bl_ops = {
	.update_status = nt37705_panel_bl_update_status,
};

static struct backlight_device *nt37705_panel_create_backlight(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 0x2ee0,
		.max_brightness = NT37705_BL_MAX,
	};

	return devm_backlight_device_register(dev, dev_name(dev), dev, dsi,
					      &nt37705_panel_bl_ops, &props);
}

static int nt37705_panel_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct nt37705_panel *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct nt37705_panel, panel,
				   &nt37705_panel_funcs, DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	ret = devm_regulator_bulk_get_const(dev, ARRAY_SIZE(nt37705_panel_supplies),
					    nt37705_panel_supplies, &ctx->supplies);
	if (ret < 0)
		return ret;

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "Failed to get reset-gpios\n");

	ctx->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_CLOCK_NON_CONTINUOUS;

	ctx->panel.prepare_prev_first = true;
	ctx->panel.backlight = nt37705_panel_create_backlight(dsi);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to create backlight\n");

	/* The panel only takes DSC. */
	ctx->dsc.dsc_version_major = 1;
	ctx->dsc.dsc_version_minor = 1;
	ctx->dsc.slice_height = 12;
	ctx->dsc.slice_width = 540;
	ctx->dsc.slice_count = 1080 / ctx->dsc.slice_width;
	ctx->dsc.bits_per_component = 10;
	ctx->dsc.bits_per_pixel = 8 << 4; /* 4 fractional bits */
	ctx->dsc.block_pred_enable = true;
	dsi->dsc = &ctx->dsc;

	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "Failed to attach to DSI host\n");
	}

	return 0;
}

static void nt37705_panel_remove(struct mipi_dsi_device *dsi)
{
	struct nt37705_panel *ctx = mipi_dsi_get_drvdata(dsi);
	int ret;

	ret = mipi_dsi_detach(dsi);
	if (ret < 0)
		dev_err(&dsi->dev, "Failed to detach from DSI host: %d\n", ret);

	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id nt37705_panel_of_match[] = {
	{ .compatible = "csot,nt37705-v1" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, nt37705_panel_of_match);

static struct mipi_dsi_driver nt37705_panel_driver = {
	.probe = nt37705_panel_probe,
	.remove = nt37705_panel_remove,
	.driver = {
		.name = "panel-novatek-nt37705",
		.of_match_table = nt37705_panel_of_match,
	},
};
module_mipi_dsi_driver(nt37705_panel_driver);

MODULE_DESCRIPTION("Novatek NT37705 AMOLED DSI panel driver");
MODULE_LICENSE("GPL");
