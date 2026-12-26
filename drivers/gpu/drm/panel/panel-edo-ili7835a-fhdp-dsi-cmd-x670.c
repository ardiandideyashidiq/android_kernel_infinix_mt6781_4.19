// SPDX-License-Identifier: GPL-2.0
/*
 * EDO AMOLED FHD+ CMD (ILI7835A) DRM Panel Driver for Infinix Note 12 (X670)
 * Timings & DT properties from stock X670 boot.elf (0x10463f8) and dtbo/dts/0.dts.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>

#include <drm/drmP.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_panel.h>

#include <video/mipi_display.h>
#include <video/of_videomode.h>
#include <video/videomode.h>

#define CONFIG_MTK_PANEL_EXT
#if defined(CONFIG_MTK_PANEL_EXT)
#include "../mediatek/mtk_panel_ext.h"
#include "../mediatek/mtk_log.h"
#include "../mediatek/mtk_drm_graphics_base.h"
#endif

struct ili7835a {
	struct device *dev;
	struct drm_panel panel;
	struct backlight_device *backlight;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *bias_gpio;

	bool prepared;
	bool enabled;
	int error;
};

#define ili7835a_dcs_write_seq_static(ctx, seq...) \
	({ \
		static const u8 d[] = { seq }; \
		ili7835a_dcs_write(ctx, d, ARRAY_SIZE(d)); \
	})

static inline struct ili7835a *panel_to_ili7835a(struct drm_panel *panel)
{
	return container_of(panel, struct ili7835a, panel);
}

static void ili7835a_dcs_write(struct ili7835a *ctx, const void *data, size_t len)
{
	struct mipi_dsi_device *dsi = to_mipi_dsi_device(ctx->dev);
	ssize_t ret;
	const char *addr = data;

	if (ctx->error < 0)
		return;

	if ((u8)*addr < 0xB0)
		ret = mipi_dsi_dcs_write_buffer(dsi, data, len);
	else
		ret = mipi_dsi_generic_write(dsi, data, len);

	if (ret < 0) {
		dev_err(ctx->dev, "error %zd writing seq: %ph\n", ret, data);
		ctx->error = ret;
	}
}

static void ili7835a_panel_init(struct ili7835a *ctx)
{
	if (!IS_ERR_OR_NULL(ctx->bias_gpio)) {
		gpiod_set_value(ctx->bias_gpio, 1);
		usleep_range(5000, 6000);
	}

	if (!IS_ERR_OR_NULL(ctx->reset_gpio)) {
		gpiod_set_value(ctx->reset_gpio, 1);
		usleep_range(5000, 6000);
		gpiod_set_value(ctx->reset_gpio, 0);
		usleep_range(5000, 6000);
		gpiod_set_value(ctx->reset_gpio, 1);
		usleep_range(15000, 16000);
	}

	/* Page 6 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x06);
	ili7835a_dcs_write_seq_static(ctx, 0x45, 0x4C);
	ili7835a_dcs_write_seq_static(ctx, 0xC7, 0x00);

	/* Page 2 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x02);
	ili7835a_dcs_write_seq_static(ctx, 0x46, 0x19);
	ili7835a_dcs_write_seq_static(ctx, 0x47, 0x1F);
	ili7835a_dcs_write_seq_static(ctx, 0x48, 0x2B);
	ili7835a_dcs_write_seq_static(ctx, 0x51, 0x20);
	ili7835a_dcs_write_seq_static(ctx, 0xB4, 0x00);
	ili7835a_dcs_write_seq_static(ctx, 0x02, 0xF8);

	/* Page 9 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x09);
	ili7835a_dcs_write_seq_static(ctx, 0x91, 0x51);

	/* Page 5 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x05);
	ili7835a_dcs_write_seq_static(ctx, 0x4D, 0x50);

	/* Page 2 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x02);
	ili7835a_dcs_write_seq_static(ctx, 0x0A, 0x22);

	/* Page 1 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x01);
	ili7835a_dcs_write_seq_static(ctx, 0x0B, 0x20);
	ili7835a_dcs_write_seq_static(ctx, 0x42, 0x41);
	ili7835a_dcs_write_seq_static(ctx, 0x4B, 0x41);
	ili7835a_dcs_write_seq_static(ctx, 0x54, 0x43);
	ili7835a_dcs_write_seq_static(ctx, 0x5D, 0x43);
	ili7835a_dcs_write_seq_static(ctx, 0xCB, 0x20);
	ili7835a_dcs_write_seq_static(ctx, 0xD0, 0x20);

	/* Page 0 */
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x00);
	ili7835a_dcs_write_seq_static(ctx, 0x53, 0x2C);
	ili7835a_dcs_write_seq_static(ctx, 0x35, 0x00);
	ili7835a_dcs_write_seq_static(ctx, 0x51, 0x00, 0x00);
	ili7835a_dcs_write_seq_static(ctx, MIPI_DCS_EXIT_SLEEP_MODE);
	msleep(120);
	ili7835a_dcs_write_seq_static(ctx, MIPI_DCS_SET_DISPLAY_ON);
	msleep(20);
}

static int ili7835a_disable(struct drm_panel *panel)
{
	struct ili7835a *ctx = panel_to_ili7835a(panel);

	if (!ctx->enabled)
		return 0;

	if (ctx->backlight) {
		ctx->backlight->props.power = FB_BLANK_POWERDOWN;
		backlight_update_status(ctx->backlight);
	}

	ctx->enabled = false;
	return 0;
}

static int ili7835a_unprepare(struct drm_panel *panel)
{
	struct ili7835a *ctx = panel_to_ili7835a(panel);

	if (!ctx->prepared)
		return 0;

	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x00);
	ili7835a_dcs_write_seq_static(ctx, MIPI_DCS_SET_DISPLAY_OFF);
	ili7835a_dcs_write_seq_static(ctx, MIPI_DCS_ENTER_SLEEP_MODE);
	msleep(120);
	ili7835a_dcs_write_seq_static(ctx, 0xFF, 0x78, 0x35, 0x06);
	ili7835a_dcs_write_seq_static(ctx, 0xC5, 0x55);

	if (!IS_ERR_OR_NULL(ctx->reset_gpio))
		gpiod_set_value(ctx->reset_gpio, 0);

	if (!IS_ERR_OR_NULL(ctx->bias_gpio))
		gpiod_set_value(ctx->bias_gpio, 0);

	ctx->error = 0;
	ctx->prepared = false;
	return 0;
}

static int ili7835a_prepare(struct drm_panel *panel)
{
	struct ili7835a *ctx = panel_to_ili7835a(panel);
	int ret;

	if (ctx->prepared)
		return 0;

	ctx->error = 0;
	ili7835a_panel_init(ctx);

	ret = ctx->error;
	if (ret < 0) {
		ctx->prepared = true;
		ili7835a_unprepare(panel);
		return ret;
	}

	ctx->prepared = true;
	return 0;
}

static int ili7835a_enable(struct drm_panel *panel)
{
	struct ili7835a *ctx = panel_to_ili7835a(panel);

	if (ctx->enabled)
		return 0;

	if (ctx->backlight) {
		ctx->backlight->props.power = FB_BLANK_UNBLANK;
		backlight_update_status(ctx->backlight);
	}

	ctx->enabled = true;
	return 0;
}

/* Stock X670 drm_display_mode from boot.elf (0x10463f8) */
static const struct drm_display_mode default_mode = {
	.clock = 163530,
	.hdisplay = 1080,
	.hsync_start = 1080 + 40,
	.hsync_end = 1080 + 40 + 10,
	.htotal = 1080 + 40 + 10 + 20,
	.vdisplay = 2400,
	.vsync_start = 2400 + 20,
	.vsync_end = 2400 + 20 + 2,
	.vtotal = 2400 + 20 + 2 + 8,
	.vrefresh = 60,
};

#if defined(CONFIG_MTK_PANEL_EXT)
static struct mtk_panel_params ext_params = {
	.pll_clk = 560,
	.cust_esd_check = 0,
	.esd_check_enable = 0,
	.physical_width_um = 69500,
	.physical_height_um = 154500,
	.data_rate = 1120,
	.dyn_fps = {
		.switch_en = 0,
		.vact_timing_fps = 60,
	},
};

static int ili7835a_setbacklight_cmdq(void *dsi, dcs_write_gce cb,
		void *handle, unsigned int level)
{
	static char bl_tb[] = { 0x51, 0x0f, 0xff };

	/*
	 * disp_aal_notify_backlight_changed() passes trans_level directly
	 * (default trans-bits=10 -> 0..1023) without AALMain down-scaling to 0..255.
	 */
	if (level > 1023)
		level = 1023;
	/* ILI7835A blanks below 8/1023 (matches stock min active level 8). */
	if (level > 0 && level < 8)
		level = 8;

	bl_tb[1] = (level >> 8) & 0x03;
	bl_tb[2] = level & 0xff;

	if (!cb)
		return -1;

	cb(dsi, handle, bl_tb, ARRAY_SIZE(bl_tb));
	return 0;
}

static int panel_ext_reset(struct drm_panel *panel, int on)
{
	struct ili7835a *ctx = panel_to_ili7835a(panel);

	if (!IS_ERR_OR_NULL(ctx->reset_gpio))
		gpiod_set_value(ctx->reset_gpio, on);

	return 0;
}

static struct mtk_panel_funcs ext_funcs = {
	.reset = panel_ext_reset,
	.set_backlight_cmdq = ili7835a_setbacklight_cmdq,
};
#endif

static int ili7835a_get_modes(struct drm_panel *panel)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(panel->drm, &default_mode);
	if (!mode) {
		dev_err(panel->drm->dev, "failed to add mode %ux%ux@%u\n",
			default_mode.hdisplay, default_mode.vdisplay,
			default_mode.vrefresh);
		return -ENOMEM;
	}

	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(panel->connector, mode);

	panel->connector->display_info.width_mm = 70;
	panel->connector->display_info.height_mm = 155;

	return 1;
}

static const struct drm_panel_funcs ili7835a_drm_funcs = {
	.disable = ili7835a_disable,
	.unprepare = ili7835a_unprepare,
	.prepare = ili7835a_prepare,
	.enable = ili7835a_enable,
	.get_modes = ili7835a_get_modes,
};

static int ili7835a_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct ili7835a *ctx;
	struct device_node *backlight;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	mipi_dsi_set_drvdata(dsi, ctx);
	ctx->dev = dev;

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_LPM | MIPI_DSI_MODE_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS;

	backlight = of_parse_phandle(dev->of_node, "backlight", 0);
	if (backlight) {
		ctx->backlight = of_find_backlight_by_node(backlight);
		of_node_put(backlight);
		if (!ctx->backlight)
			return -EPROBE_DEFER;
	}

	ctx->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio)) {
		dev_err(dev, "cannot get reset-gpios %ld\n",
			PTR_ERR(ctx->reset_gpio));
		return PTR_ERR(ctx->reset_gpio);
	}

	ctx->bias_gpio = devm_gpiod_get_optional(dev, "bias", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_gpio)) {
		dev_err(dev, "cannot get bias-gpios %ld\n",
			PTR_ERR(ctx->bias_gpio));
		return PTR_ERR(ctx->bias_gpio);
	}

	ctx->prepared = true;
	ctx->enabled = true;

	drm_panel_init(&ctx->panel);
	ctx->panel.dev = dev;
	ctx->panel.funcs = &ili7835a_drm_funcs;

	ret = drm_panel_add(&ctx->panel);
	if (ret < 0)
		return ret;

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		return ret;
	}

#if defined(CONFIG_MTK_PANEL_EXT)
	ret = mtk_panel_ext_create(dev, &ext_params, &ext_funcs, &ctx->panel);
	if (ret < 0) {
		mipi_dsi_detach(dsi);
		drm_panel_remove(&ctx->panel);
		return ret;
	}
#endif

	return 0;
}

static int ili7835a_remove(struct mipi_dsi_device *dsi)
{
	struct ili7835a *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
	return 0;
}

static const struct of_device_id ili7835a_of_match[] = {
	{ .compatible = "ili7835a,fhdp,dsi,cmd,edo,edo,x670" },
	{ }
};
MODULE_DEVICE_TABLE(of, ili7835a_of_match);

static struct mipi_dsi_driver ili7835a_driver = {
	.probe = ili7835a_probe,
	.remove = ili7835a_remove,
	.driver = {
		.name = "panel-ili7835a-fhdp-dsi-cmd-edo-edo-x670",
		.owner = THIS_MODULE,
		.of_match_table = ili7835a_of_match,
	},
};

module_mipi_dsi_driver(ili7835a_driver);

MODULE_AUTHOR("Infinix X670 Porting Team");
MODULE_DESCRIPTION("EDO ILI7835A FHD+ CMD AMOLED Panel Driver for Infinix X670");
MODULE_LICENSE("GPL v2");
