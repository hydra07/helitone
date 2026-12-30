#include "ui_app_theme.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

#include "page.h"
#include "playback/playback_service.h"
#include "settings.h"
#include "nxui/app/ui_host.h"
#include "nxui/app/ui_text_fit.h"

/* This app's side of the nx-ui shell: the policy the kit reads (UIHost) and
 * the chrome that only exists for audio playback. */

static bool music_theme_colors(uint32_t* accent, uint32_t* background) {
	*accent = Look_color(2);
	*background = Look_color(7);
	return true;
}

static bool is_light(void) {
	return Settings_get(SET_LIGHT);
}
static bool is_still(void) {
	return Settings_get(SET_STILL);
}
static int effects(void) {
	return Settings_get(SET_EFFECTS);
}

void UIAppTheme_installHost(void) {
	UIHost host = {
		.light_appearance = is_light,
		.reduced_motion = is_still,
		.effects_quality = effects,
		.screen_off = Dark_is,
		.after_present = Dark_light,
		.theme_colors = music_theme_colors,
	};
	UIHost_set(&host);
}

static int app_draw_badge_fit(SDL_Surface* screen, const char* label,
							  int x, int y, int width) {
	int inset = DP(5);
	if (width <= inset * 2 || !label || !label[0])
		return 0;
	char fitted[256];
	UITextFit_copy(font.tiny, label, width - inset * 2, fitted, sizeof(fitted));
	return fitted[0] ? UIKit_drawBadge(screen, fitted, x, y) : 0;
}

static void app_audio_format_label(char* out, size_t size, int bits, int rate) {
	char bit_label[16] = "--";
	char rate_label[24] = "--";
	if (bits > 0)
		snprintf(bit_label, sizeof(bit_label), "%d", bits);
	if (rate > 0) {
		if (rate % 1000 == 0)
			snprintf(rate_label, sizeof(rate_label), "%d", rate / 1000);
		else
			snprintf(rate_label, sizeof(rate_label), "%.1f", rate / 1000.0);
	}
	snprintf(out, size, "%s/%s", bit_label, rate_label);
}

static void app_audio_header_label(char* out, size_t size, const char* format,
								   const PlaybackSnapshot* playback) {
	char source[48], output[48];
	app_audio_format_label(source, sizeof(source), playback->source_bits_per_sample,
						   playback->source_sample_rate);
	app_audio_format_label(output, sizeof(output), playback->output_significant_bits,
						   playback->output_sample_rate);
	bool converted = playback->source_bits_per_sample != playback->output_significant_bits ||
					 playback->source_sample_rate != playback->output_sample_rate;
	/* Three things about a phone, and what comes is what it has made of the song: nothing to compare it with */
	if (playback->source == PLAYBACK_SOURCE_PHONE) {
		snprintf(out, size, "%s" UIKit_META_SEP "%s kHz", format ? format : "", output);
		return;
	}
	/* One compact bit-depth/kHz value when unchanged; show the real conversion
	 * when different rather than implying that source quality reaches the DAC. */
	snprintf(out, size, "%s %s%s%s", format ? format : "", source,
			 converted ? " \xe2\x86\x92 " : "", converted ? output : "");
}

int UIApp_drawDacHeader(SDL_Surface* screen, const char* format,
						const char* counter, const PlaybackSnapshot* playback,
						StatusSign show_setting, int content_top, int free_right) {
	if (!screen || !font.tiny || !playback ||
		playback->output_route != PLAYBACK_ROUTE_USB_DAC || Dark_is())
		return 0;
	int pad = DP(DP_EDGE), gap = DP(8);
	int height = TTF_FontHeight(font.tiny) + DP(4);
	int top_y = (UIApp_headerHeight() - height) / 2;
	if (top_y < 0)
		top_y = 0;
	if (top_y + height > content_top)
		return 0;
	int hardware_w = Status_paint(screen, show_setting);
	int right = screen->w - pad - hardware_w - gap - (free_right > 0 ? free_right + gap : 0);
	int available = right - pad;
	if (available <= 0)
		return hardware_w;
	int x = pad;
	char audio[128];
	app_audio_header_label(audio, sizeof(audio), format, playback);
	int audio_width = 0, counter_width = 0;
	Text_measure(font.tiny, audio, &audio_width, NULL);
	if (counter && counter[0])
		Text_measure(font.tiny, counter, &counter_width, NULL);
	/* The DAC is the only pill. Its name, which can be a long one, has what the audio info
	 * and the counter leave of the row, up to some eighteen letters. */
	int dac_width = available - audio_width - gap - (counter_width > 0 ? counter_width + gap : 0);
	if (dac_width < available / 3)
		dac_width = available / 3;
	if (dac_width > DP(132))
		dac_width = DP(132);
	const char* dac = playback->output_device_name[0] ? playback->output_device_name : "USB DAC";
	int used = app_draw_badge_fit(screen, dac, x, top_y, dac_width);
	if (used > 0)
		x += used + gap;
	int text_width = right - x;
	if (counter_width > 0) {
		const int width = counter_width;
		/* Omit the queue count only on cramped layouts, never squeeze the DAC or
		 * hide a quality conversion just to make room for a secondary count. */
		if (audio_width + gap + width <= text_width) {
			UIApp_drawTextFit(screen, font.tiny, counter, UIKit_palette()->text2,
							  right - width, top_y + DP(2), width);
			text_width -= width + gap;
		}
	}
	UIApp_drawTextFit(screen, font.tiny, audio, UIKit_palette()->text2,
					  x, top_y + DP(2), text_width);
	return hardware_w;
}
