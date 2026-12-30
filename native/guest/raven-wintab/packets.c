/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The packets of a context: the samples of the pens, in the units and with the items the context asked for. */
#include "wintab.h"

#define STATUS_AWAY 0x0001u
#define STATUS_INVERTED 0x0010u
#define CHUNK 16u

/* A packet before the items a context leaves out are taken away. */
struct packet {
	UINT status, time, changed, serial, cursor, buttons;
	LONG x, y;
	UINT pressure;
	int directions[3];
};

UINT packet_size(UINT items)
{
	static const BYTE sizes[] = {sizeof(HANDLE), 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 12, 12};
	UINT size = 0;
	for (UINT index = 0; index < sizeof(sizes); ++index)
		if (items & 1u << index)
			size += sizes[index];
	/* The handle makes a structure as wide as itself. */
	return items & PK_CONTEXT ? (size + sizeof(HANDLE) - 1) & ~(UINT)(sizeof(HANDLE) - 1) : size;
}

/* A place on the tablet in the units the context wants; extents of opposite signs turn the axis around. */
static LONG scale(const struct settings *settings, int axis, LONG value)
{
	const LONG in = settings->in_extent[axis], out = settings->out_extent[axis];
	const LONGLONG wide = in < 0 ? -(LONGLONG)in : in, length = out < 0 ? -(LONGLONG)out : out;
	LONGLONG at = (LONGLONG)value - settings->in_origin[axis];
	if (!wide)
		return settings->out_origin[axis];
	if ((in < 0) != (out < 0))
		at = wide - 1 - at;
	return (LONG)(settings->out_origin[axis] + (at * length - (at < 0 ? wide - 1 : 0)) / wide);
}

static void shape(const struct settings *settings, const RavenTabletSample *sample, struct packet *packet)
{
	packet->status = (sample->away ? STATUS_AWAY : 0) | (sample->cursor == 2 ? STATUS_INVERTED : 0);
	packet->time = sample->time;
	packet->serial = sample->serial;
	packet->cursor = sample->tablet * 3 + sample->cursor;
	packet->buttons = sample->buttons;
	packet->x = scale(settings, 0, sample->x);
	packet->y = scale(settings, 1, sample->y);
	packet->pressure = sample->pressure;
	packet->directions[0] = sample->azimuth;
	packet->directions[1] = sample->altitude;
	packet->directions[2] = sample->twist;
	packet->changed = 0;
}

static UINT changes(const struct packet *now, const struct packet *before)
{
	return PK_SERIAL | (now->status != before->status ? PK_STATUS : 0) | (now->time != before->time ? PK_TIME : 0) |
		(now->cursor != before->cursor ? PK_CURSOR : 0) | (now->buttons != before->buttons ? PK_BUTTONS : 0) |
		(now->x != before->x ? PK_X : 0) | (now->y != before->y ? PK_Y : 0) | (now->pressure != before->pressure ? PK_PRESSURE : 0) |
		(memcmp(now->directions, before->directions, sizeof(now->directions)) ? PK_ORIENTATION : 0);
}

/* The button that changed, as a relative item tells it: its number, and in the upper half 1 as it goes up and 2 as it goes down. */
static UINT button_change(UINT now, UINT before)
{
	for (UINT index = 0; index < 3; ++index)
		if ((now ^ before) & 1u << index)
			return index | (now & 1u << index ? 2u : 1u) << 16;
	return 0;
}

static BYTE *put(BYTE *out, const void *value, UINT size)
{
	memcpy(out, value, size);
	return out + size;
}
