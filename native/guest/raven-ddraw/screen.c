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

HRESULT each_mode(DWORD flags, const DDSURFACEDESC2 *filter, HRESULT (*tell)(void *context, DDSURFACEDESC2 *mode), void *context)
{
	DDSURFACEDESC2 mode;
	DEVMODEW listed = {.dmSize = sizeof listed};
	const DWORD rate = flags & DDEDM_REFRESHRATES ? screen_rate() : 0;
	for (int at = 0; at < (int)ARRAYSIZE(small) * 3; ++at) {
		describe_mode(&mode, small[at / 3].cx, small[at / 3].cy, at % 3 == 0 ? 8 : at % 3 == 1 ? 16 : 32, rate);
		if (wanted_mode(&mode, filter) && tell(context, &mode) == DDENUMRET_CANCEL)
			return DD_OK;
	}
	for (DWORD at = 0; EnumDisplaySettingsW(NULL, at, &listed); ++at) {
		describe_mode(&mode, listed.dmPelsWidth, listed.dmPelsHeight, listed.dmBitsPerPel, rate);
		if (wanted_mode(&mode, filter) && tell(context, &mode) == DDENUMRET_CANCEL)
			return DD_OK;
	}
	return DD_OK;
}

/* ---- the window that fills the screen ---- */

/* As Windows does to it, the window loses its frame, comes to the front and covers the screen. */
static void fill_screen(draw *self)
{
	if (!self->window || self->level & DDSCL_NOWINDOWCHANGES)
		return;
	if (!self->filled) {
		self->filled = TRUE;
		self->style = GetWindowLongPtrW(self->window, GWL_STYLE);
		self->more_style = GetWindowLongPtrW(self->window, GWL_EXSTYLE);
		GetWindowRect(self->window, &self->place);
		SetWindowLongPtrW(self->window, GWL_STYLE, (self->style & ~(LONG_PTR)(WS_CAPTION | WS_THICKFRAME)) | WS_VISIBLE);
		SetWindowLongPtrW(self->window, GWL_EXSTYLE, self->more_style & ~(LONG_PTR)(WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME));
	}
	SetWindowPos(self->window, HWND_TOPMOST, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

static void leave_screen(draw *self)
{
	if (!self->filled)
		return;
	self->filled = FALSE;
	if (!IsWindow(self->window))
		return;
	/* What the program changed itself in the meantime stays. */
	const LONG_PTR now = GetWindowLongPtrW(self->window, GWL_STYLE);
	SetWindowLongPtrW(self->window, GWL_STYLE, now | (self->style & (WS_CAPTION | WS_THICKFRAME)));
	SetWindowLongPtrW(self->window, GWL_EXSTYLE, self->more_style);
	SetWindowPos(self->window, self->more_style & WS_EX_TOPMOST ? HWND_TOPMOST : HWND_NOTOPMOST, self->place.left, self->place.top, self->place.right - self->place.left,
		self->place.bottom - self->place.top, SWP_FRAMECHANGED | SWP_NOACTIVATE);
}

HRESULT restore_mode(draw *self)
{
	if (self->changed) {
		self->changed = FALSE;
		self->depth = 32;
		ChangeDisplaySettingsExW(NULL, NULL, NULL, 0, NULL);
		lose_primary(self);
	}
	return DD_OK;
}

HRESULT set_mode(draw *self, DWORD width, DWORD height, DWORD depth, DWORD rate, DWORD flags)
{
	DEVMODEW mode = {.dmSize = sizeof mode, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL, .dmPelsWidth = width, .dmPelsHeight = height, .dmBitsPerPel = depth == 24 ? 32 : depth == 15 ? 16 : depth};
	if (!width || !height || !depth) {
		DDSURFACEDESC2 now;
		current_mode(self, &now);
		if (!width && !height)
			mode.dmPelsWidth = now.dwWidth, mode.dmPelsHeight = now.dwHeight;
		else if (!width || !height)
			return DDERR_INVALIDMODE;
		if (!depth)
			mode.dmBitsPerPel = self->depth;
	}
	if (ChangeDisplaySettingsExW(NULL, &mode, NULL, CDS_FULLSCREEN, NULL) != DISP_CHANGE_SUCCESSFUL)
		return DDERR_UNSUPPORTED;
	self->changed = TRUE;
	self->depth = mode.dmBitsPerPel;
	lose_primary(self);
	if (self->level & DDSCL_EXCLUSIVE)
		fill_screen(self);
	return DD_OK;
}

static draw *exclusive;

HRESULT set_level(draw *self, HWND window, DWORD flags)
{
	static const DWORD known = 0x3fdf, modifiers = DDSCL_ALLOWREBOOT | DDSCL_ALLOWMODEX | DDSCL_MULTITHREADED | DDSCL_FPUSETUP | DDSCL_FPUPRESERVE | DDSCL_NOWINDOWCHANGES;
	if (flags & ~known || (window && !IsWindow(window)))
		return DDERR_INVALIDPARAMS;
	if (flags & DDSCL_SETFOCUSWINDOW) {
		if (flags & ~(DDSCL_SETFOCUSWINDOW | modifiers))
			return DDERR_INVALIDPARAMS;
		return DD_OK;
	}
	if (flags & DDSCL_NORMAL ? flags & DDSCL_EXCLUSIVE : (flags & (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)) != (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN))
		return DDERR_INVALIDPARAMS;
	if (flags & DDSCL_CREATEDEVICEWINDOW && !(flags & DDSCL_EXCLUSIVE))
		return DDERR_INVALIDPARAMS;
	if (flags & DDSCL_EXCLUSIVE) {
		if (!window && !(flags & DDSCL_CREATEDEVICEWINDOW))
			return DDERR_INVALIDPARAMS;
		if (exclusive && exclusive != self)
			return DDERR_EXCLUSIVEMODEALREADYSET;
		if (window && GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD)
			return DDERR_INVALIDPARAMS;
	}
	const BOOL was = (self->level & DDSCL_EXCLUSIVE) != 0;
	if (was && (!(flags & DDSCL_EXCLUSIVE) || window != self->window)) {
		leave_screen(self);
		exclusive = NULL;
	}
	if (was && !(flags & DDSCL_EXCLUSIVE))
		restore_mode(self);
	self->window = window;
	self->level = flags;
	self->leveled = TRUE;
	if (flags & DDSCL_EXCLUSIVE) {
		if (!window) {
			self->own_window = self->window = CreateWindowExW(0, L"Static", L"", WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, NULL, NULL);
			if (!self->window)
				return DDERR_GENERIC;
		}
		exclusive = self;
		fill_screen(self);
	}
	return DD_OK;
}

void leave_level(draw *self)
{
	leave_screen(self);
	restore_mode(self);
	if (exclusive == self)
		exclusive = NULL;
	if (self->own_window)
		DestroyWindow(self->own_window);
}
