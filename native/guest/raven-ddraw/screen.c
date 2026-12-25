/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The screen as a program shares it: its modes, the window that fills it, and the time of its refreshes. */
#include "directdraw.h"

/* ---- time ---- */

static LONGLONG clock_now(LONGLONG *second)
{
	LARGE_INTEGER now, rate;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&rate);
	*second = rate.QuadPart;
	return now.QuadPart;
}

static DWORD screen_rate(void)
{
	static DWORD rate;
	if (!rate) {
		DEVMODEW mode = {.dmSize = sizeof mode};
		rate = EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60;
	}
	return rate;
}

/* The refreshes since the system started, with how much of the current one has gone in thousandths. */
LONGLONG refreshes(int *gone)
{
	LONGLONG second;
	const LONGLONG now = clock_now(&second), rate = screen_rate();
	const LONGLONG whole_seconds = now / second, rest = now % second * rate;
	if (gone)
		*gone = (int)(rest % second * 1000 / second);
	return whole_seconds * rate + rest / second;
}

/* Waits for the first refresh after the one of that number. */
void wait_refresh(LONGLONG after)
{
	for (;;) {
		int gone;
		if (refreshes(&gone) > after)
			return;
		const int left = (1000 - gone) / (int)screen_rate();
		if (left > 1)
			Sleep(left - 1);
		else
			SwitchToThread();
	}
}

/* ---- modes ---- */

/* Small screens that cards could show and no display lists any more; programs of that time still ask for them. */
static const SIZE small[] = {{320, 200}, {320, 240}, {400, 300}, {512, 384}, {640, 400}};

static const DDPIXELFORMAT numbers = {sizeof(DDPIXELFORMAT), DDPF_RGB | DDPF_PALETTEINDEXED8, 0, {8}, {0}, {0}, {0}, {0}},
	words = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {16}, {0xf800}, {0x7e0}, {0x1f}, {0}}, colors = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {32}, {0xff0000}, {0xff00}, {0xff}, {0}};

static const DDPIXELFORMAT *format_of_depth(DWORD depth) { return depth == 8 ? &numbers : depth == 16 ? &words : &colors; }

void screen_format(const draw *from, DDPIXELFORMAT *out) { *out = *format_of_depth(from->depth); }

static void describe_mode(DDSURFACEDESC2 *out, int width, int height, DWORD depth, DWORD rate)
{
	*out = (DDSURFACEDESC2){.dwSize = sizeof *out, .dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE, .dwWidth = width, .dwHeight = height,
		.lPitch = width * (int)depth / 8, .dwRefreshRate = rate, .ddpfPixelFormat = *format_of_depth(depth)};
}

HRESULT current_mode(const draw *from, DDSURFACEDESC2 *out)
{
	describe_mode(out, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), from->depth, screen_rate());
	return DD_OK;
}

static BOOL wanted_mode(const DDSURFACEDESC2 *mode, const DDSURFACEDESC2 *filter)
{
	return !filter || ((!(filter->dwFlags & DDSD_WIDTH) || filter->dwWidth == mode->dwWidth) && (!(filter->dwFlags & DDSD_HEIGHT) || filter->dwHeight == mode->dwHeight) &&
		(!(filter->dwFlags & DDSD_PIXELFORMAT) || !filter->ddpfPixelFormat.dwRGBBitCount || filter->ddpfPixelFormat.dwRGBBitCount == mode->ddpfPixelFormat.dwRGBBitCount));
}
