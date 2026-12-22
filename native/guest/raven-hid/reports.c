/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven HID component: what a report says, by the preparsed data of its device. The data is the block the runtime writes when a device is
 * opened (native/nt/hid_report.cpp), in the layout that programs which read it themselves know. */
#include <windows.h>
#include <hidsdi.h>
#include <string.h>

enum { is_array = 1, is_button = 4, is_absolute = 8, is_range = 0x10, has_strings = 0x40, has_designators = 0x80 };

struct caps_info {
	USHORT first, count, last, length;
};

struct control {
	USAGE page;
	UCHAR report, bit;
	USHORT size, count, byte, bits;
	ULONG field;
	USHORT next_byte, collection;
	USAGE collection_page, collection_usage;
	UCHAR flags, reserved[3];
	ULONG unknown[8];
	USAGE usage_low, usage_high;
	USHORT string_low, string_high, designator_low, designator_high, data_low, data_high;
	/* A button has its logical range alone in front; a value first says whether it has a position of rest. */
	LONG range[5];
	ULONG units, exponent;
};

struct collection {
	USAGE usage, page;
	USHORT parent, children, sibling, child;
	ULONG type;
};

struct preparsed {
	char magic[8];
	USAGE usage, page;
	USHORT reserved[2];
	struct caps_info kinds[3];
	USHORT collections_at, collections;
	struct control controls[1];
};

C_ASSERT(sizeof(struct control) == 104 && FIELD_OFFSET(struct preparsed, controls) == 44);

static const struct preparsed *parsed(PHIDP_PREPARSED_DATA data)
{
	const struct preparsed *known = (const struct preparsed *)data;
	return known && !memcmp(known->magic, "HidP KDR", 8) ? known : NULL;
}

/* Checks what most calls are given; the controls of the kind follow. */
static NTSTATUS check(const struct preparsed *data, HIDP_REPORT_TYPE kind, const char *report, ULONG length)
{
	if (!data)
		return HIDP_STATUS_INVALID_PREPARSED_DATA;
	if ((ULONG)kind > HidP_Feature)
		return HIDP_STATUS_INVALID_REPORT_TYPE;
	return report && length != data->kinds[kind].length ? HIDP_STATUS_INVALID_REPORT_LENGTH : HIDP_STATUS_SUCCESS;
}

static const struct control *controls_of(const struct preparsed *data, HIDP_REPORT_TYPE kind, ULONG *count)
{
	*count = data->kinds[kind].count;
	return data->controls + data->kinds[kind].first;
}

/* A page or usage of 0 and an unspecified collection stand for any. */
static BOOL matches(const struct control *control, USAGE page, USHORT collection, USAGE usage)
{
	if ((page && page != control->page) || (usage && (usage < control->usage_low || usage > control->usage_high)))
		return FALSE;
	return !collection || collection == control->collection || (collection == HIDP_LINK_COLLECTION_ROOT && !control->collection);
}

static ULONG get_bits(const char *report, ULONG at, ULONG count)
{
	ULONG value = 0;
	for (ULONG bit = 0; bit < count && bit < 32; ++bit)
		value |= (ULONG)((UCHAR)report[(at + bit) / 8] >> (at + bit) % 8 & 1) << bit;
	return value;
}

static void put_bits(char *report, ULONG at, ULONG count, ULONG value)
{
	for (ULONG bit = 0; bit < count; ++bit) {
		const char mask = (char)(1 << (at + bit) % 8);
		if (bit < 32 && value >> bit & 1)
			report[(at + bit) / 8] |= mask;
		else
			report[(at + bit) / 8] &= ~mask;
	}
}
