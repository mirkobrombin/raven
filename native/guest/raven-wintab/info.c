/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* WTInfo: the tablets, their pens and the contexts to start from. */
#include "wintab.h"

/* Every tablet stands for three cursors, in the order its programs know from the drivers of the time: a puck, the tip and the eraser. */
#define CURSORS 3u
/* The kinds of cursor, as the drivers number them: a puck, the tip of a stylus and its eraser. */
static const UINT cursor_types[CURSORS] = {0x0006, 0x0802, 0x080a};
#define EVERY_BUTTON 0xffffffffu

struct axis {
	LONG least, most;
	UINT unit;
	DWORD resolution;
};
enum { NO_UNIT, INCHES, CENTIMETERS, CIRCLE };

static UINT give(void *out, const void *value, UINT size)
{
	if (out)
		memcpy(out, value, size);
	return size;
}

static UINT give_number(void *out, UINT value)
{
	return give(out, &value, sizeof(value));
}

static UINT give_short(void *out, WORD value)
{
	return give(out, &value, sizeof(value));
}

static UINT give_text(void *out, const WCHAR *text, BOOL wide)
{
	if (wide)
		return give(out, text, (lstrlenW(text) + 1) * sizeof(WCHAR));
	return (UINT)WideCharToMultiByte(CP_ACP, 0, text, -1, out, out ? RAVEN_TABLET_NAME * 2 : 0, NULL, NULL);
}

UINT tablets(void)
{
	WCHAR name[RAVEN_TABLET_NAME];
	UINT count = 0;
	while (RavenTabletName(count, name))
		++count;
	return count;
}

static int across(void)
{
	return GetSystemMetrics(SM_CXVIRTUALSCREEN);
}

static int down(void)
{
	return GetSystemMetrics(SM_CYVIRTUALSCREEN);
}

/* The whole tablet: in its own steps, or on the screens when it moves the pointer. The y axis points up in both. */
void default_context(struct description *about, BOOL system, UINT device)
{
	struct settings *to = &about->settings;
	ZeroMemory(about, sizeof(*about));
	lstrcpyW(about->name, system ? L"System context" : L"Digitizing context");
	to->options = system ? CXO_SYSTEM : 0;
	to->message_base = MESSAGE_BASE;
	to->device = device;
	to->rate = 200;
	to->items = PK_KNOWN;
	to->moves = PK_BUTTONS | PK_X | PK_Y | PK_PRESSURE | PK_ORIENTATION;
	to->buttons_down = to->buttons_up = EVERY_BUTTON;
	to->in_extent[0] = across() * RAVEN_TABLET_STEPS;
	to->in_extent[1] = down() * RAVEN_TABLET_STEPS;
	to->system_origin[0] = GetSystemMetrics(SM_XVIRTUALSCREEN);
	to->system_origin[1] = GetSystemMetrics(SM_YVIRTUALSCREEN);
	to->system_extent[0] = across();
	to->system_extent[1] = down();
	for (int index = 0; index < 2; ++index) {
		to->out_origin[index] = system ? to->system_origin[index] : 0;
		to->out_extent[index] = system ? to->system_extent[index] : to->in_extent[index];
		to->system_sensitivity[index] = ONE;
	}
	for (int index = 0; index < 3; ++index)
		to->sensitivity[index] = ONE;
}
