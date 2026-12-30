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

static void write_packet(const struct context *context, const RavenTabletSample *sample, const RavenTabletSample *previous, BYTE *out)
{
	const struct settings *settings = &context->about.settings;
	const UINT items = settings->items, relative = settings->relative;
	const HANDLE handle = (HANDLE)(ULONG_PTR)context->id;
	struct packet now, before;
	int numbers[6] = {0};
	shape(settings, sample, &now);
	shape(settings, previous, &before);
	now.changed = changes(&now, &before);
	ZeroMemory(out, packet_size(items));
	if (items & PK_CONTEXT)
		out = put(out, &handle, sizeof(handle));
	for (UINT item = PK_STATUS, index = 0; item <= PK_CURSOR; item <<= 1, ++index)
		if (items & item)
			out = put(out, (const UINT *)&now + index, 4);
	if (relative & PK_BUTTONS)
		now.buttons = button_change(now.buttons, before.buttons);
	numbers[0] = now.x - (relative & PK_X ? before.x : 0);
	numbers[1] = now.y - (relative & PK_Y ? before.y : 0);
	numbers[3] = (int)now.pressure - (relative & PK_PRESSURE ? (int)before.pressure : 0);
	if (items & PK_BUTTONS)
		out = put(out, &now.buttons, 4);
	for (UINT item = PK_X, index = 0; item <= PK_BARREL_PRESSURE; item <<= 1, ++index)
		if (items & item)
			out = put(out, &numbers[index], 4);
	for (int index = 0; relative & PK_ORIENTATION && index < 3; ++index)
		now.directions[index] -= before.directions[index];
	if (items & PK_ORIENTATION)
		put(out, now.directions, sizeof(now.directions));
}

/* The packets with serial numbers from `first` to `last` that are still in the queue, at most `room` of them written to `out`; with `take`
 * they leave it, together with those before them. Returns how many were written, and in `all` how many there are. */
static int read_packets(HANDLE handle, UINT first, UINT last, int room, BYTE *out, BOOL take, int *all)
{
	RavenTabletSample chunk[CHUNK], previous;
	int written = 0;
	UINT read, after;
	*all = 0;
	EnterCriticalSection(&contexts_lock);
	struct context *context = find_context(handle);
	if (context) {
		const UINT size = packet_size(context->about.settings.items);
		after = context->taken;
		previous = context->last;
		while (after < last && (read = RavenTabletRead(context->id, after, chunk, CHUNK)) != 0) {
			for (UINT index = 0; index < read; ++index) {
				const RavenTabletSample *sample = &chunk[index];
				if (sample->serial > last || (take && written >= room && sample->serial >= first))
					goto done;
				if (sample->serial >= first) {
					++*all;
					if (written < room) {
						if (out)
							write_packet(context, sample, &previous, out + (size_t)written * size);
						++written;
					}
				}
				previous = *sample;
				if (take) {
					context->taken = sample->serial;
					context->last = *sample;
				}
			}
			after = chunk[read - 1].serial;
		}
	}
done:
	LeaveCriticalSection(&contexts_lock);
	return written;
}

int WINAPI WTPacketsGet(HANDLE context, int room, void *packets)
{
	int all;
	return read_packets(context, 0, 0xffffffff, room, packets, TRUE, &all);
}

int WINAPI WTPacketsPeek(HANDLE context, int room, void *packets)
{
	int all;
	return read_packets(context, 0, 0xffffffff, room, packets, FALSE, &all);
}

BOOL WINAPI WTPacket(HANDLE context, UINT serial, void *packet)
{
	int all;
	return serial && read_packets(context, serial, serial, 1, packet, TRUE, &all) == 1;
}

int WINAPI WTDataGet(HANDLE context, UINT first, UINT last, int room, void *packets, int *written)
{
	int all, count;
	read_packets(context, first, last, 0, NULL, FALSE, &all);
	count = read_packets(context, first, last, room, packets, TRUE, &(int){0});
	if (written)
		*written = count;
	return all;
}

int WINAPI WTDataPeek(HANDLE context, UINT first, UINT last, int room, void *packets, int *written)
{
	int all;
	const int count = read_packets(context, first, last, room, packets, FALSE, &all);
	if (written)
		*written = count;
	return all;
}

/* The serial numbers of the oldest and the newest packet in the queue. */
BOOL WINAPI WTQueuePacketsEx(HANDLE handle, UINT *oldest, UINT *newest)
{
	RavenTabletSample chunk[CHUNK];
	UINT first = 0, last = 0, read;
	EnterCriticalSection(&contexts_lock);
	const struct context *context = find_context(handle);
	for (UINT after = context ? context->taken : 0; context && (read = RavenTabletRead(context->id, after, chunk, CHUNK)) != 0; after = last) {
		if (!first)
			first = chunk[0].serial;
		last = chunk[read - 1].serial;
	}
	LeaveCriticalSection(&contexts_lock);
	if (!first)
		return FALSE;
	if (oldest)
		*oldest = first;
	if (newest)
		*newest = last;
	return TRUE;
}

DWORD WINAPI WTQueuePackets(HANDLE context)
{
	UINT oldest, newest;
	return WTQueuePacketsEx(context, &oldest, &newest) ? MAKELONG(oldest, newest) : 0;
}

/* The runtime keeps more packets than a program asks for: the size is only what the program is told. */
int WINAPI WTQueueSizeGet(HANDLE handle)
{
	EnterCriticalSection(&contexts_lock);
	const struct context *context = find_context(handle);
	const int size = context ? context->queue : 0;
	LeaveCriticalSection(&contexts_lock);
	return size;
}

BOOL WINAPI WTQueueSizeSet(HANDLE handle, int size)
{
	EnterCriticalSection(&contexts_lock);
	struct context *context = size > 0 && size <= (int)RAVEN_TABLET_SAMPLES ? find_context(handle) : NULL;
	if (context)
		context->queue = size;
	LeaveCriticalSection(&contexts_lock);
	return context != NULL;
}
