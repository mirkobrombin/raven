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

static UINT interface_info(UINT item, void *out, BOOL wide)
{
	switch (item) {
	case 1: return give_text(out, L"Raven tablet interface", wide);
	case 2: return give_short(out, 0x0104);
	case 3: return give_short(out, 0x0100);
	case 4: return give_number(out, tablets());
	case 5: return give_number(out, tablets() * CURSORS);
	case 6: return give_number(out, CONTEXTS);
	case 7: return give_number(out, CXO_SYSTEM | CXO_MESSAGES | CXO_CSRMESSAGES);
	case 8: return give_number(out, sizeof(struct description));
	case 9: case 10: return give_number(out, 0);
	}
	return 0;
}

static UINT status_info(UINT item, void *out)
{
	switch (item) {
	case 1: return give_number(out, open_contexts(FALSE));
	case 2: return give_number(out, open_contexts(TRUE));
	case 3: return give_number(out, 200);
	case 4: return give_number(out, PK_KNOWN);
	case 5: return give_number(out, 0);
	case 6: return give_number(out, open_contexts(TRUE) != 0);
	case 7: case 8: return give_number(out, 7);
	}
	return 0;
}

static UINT context_info(UINT item, void *out, BOOL wide, BOOL system, UINT device)
{
	struct description about;
	default_context(&about, system, device);
	if (item == 1)
		return give_text(out, about.name, wide);
	return item <= 34 ? give_number(out, ((const UINT *)&about.settings)[item - 2]) : 0;
}

static UINT device_info(UINT device, UINT item, void *out, BOOL wide)
{
	/* The tablet stands for the screens, 96 pixels of which make an inch. */
	const DWORD resolution = (DWORD)(((ULONGLONG)96 * 100 * RAVEN_TABLET_STEPS << 16) / 254);
	const struct axis place[] = {{0, across() * RAVEN_TABLET_STEPS - 1, CENTIMETERS, resolution},
		{0, down() * RAVEN_TABLET_STEPS - 1, CENTIMETERS, resolution}, {0, 0, NO_UNIT, 0}};
	const struct axis pressure = {0, RAVEN_TABLET_PRESSURE, NO_UNIT, 0}, none = {0, 0, NO_UNIT, 0};
	const struct axis directions[] = {{0, 3600, CIRCLE, 3600 * ONE}, {-900, 900, CIRCLE, 3600 * ONE}, {0, 3600, CIRCLE, 3600 * ONE}};
	const struct axis turns[] = {none, none, none};
	WCHAR name[RAVEN_TABLET_NAME];
	if (!RavenTabletName(device, name))
		return 0;
	switch (item) {
	case 1: return give_text(out, name, wide);
	/* The tablet feels a pen before it touches. */
	case 2: return give_number(out, 4);
	case 3: return give_number(out, CURSORS);
	case 4: return give_number(out, device * CURSORS);
	case 5: return give_number(out, 200);
	case 6: return give_number(out, PK_KNOWN);
	case 7: case 8: case 9: case 10: case 11: return give_number(out, 0);
	case 12: case 13: case 14: return give(out, &place[item - 12], sizeof(struct axis));
	case 15: return give(out, &pressure, sizeof(pressure));
	case 16: return give(out, &none, sizeof(none));
	case 17: return give(out, directions, sizeof(directions));
	case 18: return give(out, turns, sizeof(turns));
	case 19: return give_text(out, L"", wide);
	}
	return 0;
}
