/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: ChooseColor. The basic colors and the program's sixteen custom ones are two grids; the wider form adds the
 * field of hues and saturations, the bar of luminosities and the numbers, which all move together. The control numbers are those of
 * colordlg.h, which programs use in templates and hooks of their own. */
#include "commdlg.h"
#include <colordlg.h>

/* Hue runs from 0 to 239, saturation and luminosity from 0 to 240, as the numbers of the dialog do. */
#define RANGE 240
#define COLUMNS 8

typedef struct ColorDialog {
	CHOOSECOLORW *request;
	Hook hook;
	COLORREF color;
	int hue, saturation, luminosity;
	/* The place in the custom colors the next one is added at. */
	int next;
	BOOL full, setting;
	UINT accepted, set_color;
} ColorDialog;

static const DWORD basic_colors[48] = {
	0xff8080, 0xffff80, 0x80ff80, 0x00ff80, 0x80ffff, 0x0080ff, 0xff80c0, 0xff80ff, 0xff0000, 0xffff00, 0x80ff00, 0x00ff40, 0x00ffff, 0x0080c0, 0x8080c0, 0xff00ff,
	0x804040, 0xff8040, 0x00ff00, 0x008080, 0x004080, 0x8080ff, 0x800040, 0xff0080, 0x800000, 0xff8000, 0x008000, 0x008040, 0x0000ff, 0x0000a0, 0x800080, 0x8000ff,
	0x400000, 0x804000, 0x004000, 0x004040, 0x000080, 0x000040, 0x400040, 0x400080, 0x000000, 0x808000, 0x808040, 0x808080, 0x408080, 0xc0c0c0, 0x400040, 0xffffff,
};

static COLORREF basic(int index) { return RGB(basic_colors[index] >> 16, basic_colors[index] >> 8, basic_colors[index]); }

static int limited(int value, int low, int high) { return value < low ? low : value > high ? high : value; }

static void to_hsl(COLORREF color, int *hue, int *saturation, int *luminosity)
{
	const int red = GetRValue(color), green = GetGValue(color), blue = GetBValue(color);
	const int high = max(red, max(green, blue)), low = min(red, min(green, blue)), sum = high + low, spread = high - low;
	*luminosity = (sum * RANGE + 255) / 510;
	if (!spread) {
		*saturation = 0;
		*hue = RANGE * 2 / 3;
		return;
	}
	const int room = *luminosity <= RANGE / 2 ? sum : 510 - sum;
	*saturation = (spread * RANGE + room / 2) / room;
	const int from_red = ((high - red) * (RANGE / 6) + spread / 2) / spread, from_green = ((high - green) * (RANGE / 6) + spread / 2) / spread;
	const int from_blue = ((high - blue) * (RANGE / 6) + spread / 2) / spread;
	*hue = high == red ? from_blue - from_green : high == green ? RANGE / 3 + from_red - from_blue : RANGE * 2 / 3 + from_green - from_red;
	*hue = (*hue + RANGE) % RANGE;
}

static int channel(int low, int high, int hue)
{
	hue = (hue + RANGE) % RANGE;
	int value = low;
	if (hue < RANGE / 6)
		value = low + ((high - low) * hue + RANGE / 12) / (RANGE / 6);
	else if (hue < RANGE / 2)
		value = high;
	else if (hue < RANGE * 2 / 3)
		value = low + ((high - low) * (RANGE * 2 / 3 - hue) + RANGE / 12) / (RANGE / 6);
	return limited((value * 255 + RANGE / 2) / RANGE, 0, 255);
}

static COLORREF from_hsl(int hue, int saturation, int luminosity)
{
	const int high = luminosity <= RANGE / 2 ? (luminosity * (RANGE + saturation) + RANGE / 2) / RANGE :
		luminosity + saturation - (luminosity * saturation + RANGE / 2) / RANGE;
	const int low = 2 * luminosity - high;
	return RGB(channel(low, high, hue + RANGE / 3), channel(low, high, hue), channel(low, high, hue - RANGE / 3));
}
