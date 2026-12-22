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

static ULONG first_bit(const struct control *control)
{
	return control->byte * 8 + control->bit;
}

/* The usage a place of an array of buttons holds, 0 for none. */
static USAGE array_usage(const struct control *control, const char *report, ULONG place)
{
	const LONG value = (LONG)get_bits(report, first_bit(control) + place * control->size, control->size);
	const LONG usage = value - control->range[0] + control->usage_low;
	return value >= control->range[0] && value <= control->range[1] && usage <= control->usage_high ? (USAGE)usage : 0;
}

static ULONG usages(const struct control *control)
{
	return control->usage_high - control->usage_low + 1u;
}

NTSTATUS NTAPI HidP_GetCaps(PHIDP_PREPARSED_DATA preparsed, PHIDP_CAPS caps)
{
	const struct preparsed *data = parsed(preparsed);
	USHORT *numbers;
	if (!data)
		return HIDP_STATUS_INVALID_PREPARSED_DATA;
	memset(caps, 0, sizeof *caps);
	caps->Usage = data->usage;
	caps->UsagePage = data->page;
	caps->InputReportByteLength = data->kinds[0].length;
	caps->OutputReportByteLength = data->kinds[1].length;
	caps->FeatureReportByteLength = data->kinds[2].length;
	caps->NumberLinkCollectionNodes = data->collections;
	/* The buttons, the values and the data of each kind, one kind after the other. */
	numbers = &caps->NumberInputButtonCaps;
	for (ULONG kind = 0; kind < 3; ++kind, numbers += 3) {
		ULONG count;
		const struct control *control = controls_of(data, kind, &count);
		for (; count--; ++control) {
			++numbers[control->flags & is_button ? 0 : 1];
			numbers[2] += (USHORT)usages(control);
		}
	}
	return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetLinkCollectionNodes(PHIDP_LINK_COLLECTION_NODE nodes, PULONG length, PHIDP_PREPARSED_DATA preparsed)
{
	const struct preparsed *data = parsed(preparsed);
	const struct collection *collection;
	const ULONG room = *length;
	if (!data)
		return HIDP_STATUS_INVALID_PREPARSED_DATA;
	*length = data->collections;
	if (room < data->collections)
		return HIDP_STATUS_BUFFER_TOO_SMALL;
	collection = (const struct collection *)((const char *)data->controls + data->collections_at);
	for (ULONG index = 0; index < data->collections; ++index, ++collection, ++nodes) {
		memset(nodes, 0, sizeof *nodes);
		nodes->LinkUsage = collection->usage;
		nodes->LinkUsagePage = collection->page;
		nodes->Parent = collection->parent;
		nodes->NumberOfChildren = collection->children;
		nodes->NextSibling = collection->sibling;
		nodes->FirstChild = collection->child;
		nodes->CollectionType = collection->type & 0xff;
	}
	return HIDP_STATUS_SUCCESS;
}

static void describe_button(const struct control *control, HIDP_BUTTON_CAPS *caps)
{
	memset(caps, 0, sizeof *caps);
	caps->UsagePage = control->page;
	caps->ReportID = control->report;
	caps->BitField = (USHORT)control->field;
	caps->LinkCollection = control->collection;
	caps->LinkUsage = control->collection_usage;
	caps->LinkUsagePage = control->collection_page;
	caps->IsRange = !!(control->flags & is_range);
	caps->IsStringRange = !!(control->flags & has_strings);
	caps->IsDesignatorRange = !!(control->flags & has_designators);
	caps->IsAbsolute = !!(control->flags & is_absolute);
	memcpy(&caps->Range, &control->usage_low, sizeof caps->Range);
}

static void describe_value(const struct control *control, HIDP_VALUE_CAPS *caps)
{
	memset(caps, 0, sizeof *caps);
	caps->UsagePage = control->page;
	caps->ReportID = control->report;
	caps->BitField = (USHORT)control->field;
	caps->LinkCollection = control->collection;
	caps->LinkUsage = control->collection_usage;
	caps->LinkUsagePage = control->collection_page;
	caps->IsRange = !!(control->flags & is_range);
	caps->IsStringRange = !!(control->flags & has_strings);
	caps->IsDesignatorRange = !!(control->flags & has_designators);
	caps->IsAbsolute = !!(control->flags & is_absolute);
	caps->HasNull = control->range[0] & 1;
	caps->BitSize = control->size;
	caps->ReportCount = control->flags & is_range ? 1 : control->count;
	caps->UnitsExp = control->exponent;
	caps->Units = control->units;
	caps->LogicalMin = control->range[1];
	caps->LogicalMax = control->range[2];
	caps->PhysicalMin = control->range[3];
	caps->PhysicalMax = control->range[4];
	memcpy(&caps->Range, &control->usage_low, sizeof caps->Range);
}

static NTSTATUS list_caps(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, void *caps, USHORT *length, PHIDP_PREPARSED_DATA preparsed, ULONG buttons)
{
	const struct preparsed *data = parsed(preparsed);
	const NTSTATUS status = check(data, kind, NULL, 0);
	const struct control *control;
	const USHORT room = *length;
	ULONG count;
	if (status != HIDP_STATUS_SUCCESS)
		return status;
	*length = 0;
	for (control = controls_of(data, kind, &count); count--; ++control) {
		if ((control->flags & is_button) != buttons || !matches(control, page, collection, usage))
			continue;
		if (*length < room && buttons)
			describe_button(control, (HIDP_BUTTON_CAPS *)caps + *length);
		else if (*length < room)
			describe_value(control, (HIDP_VALUE_CAPS *)caps + *length);
		++*length;
	}
	return !*length ? HIDP_STATUS_USAGE_NOT_FOUND : *length > room ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetSpecificButtonCaps(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, PHIDP_BUTTON_CAPS caps, PUSHORT length, PHIDP_PREPARSED_DATA preparsed)
{
	return list_caps(kind, page, collection, usage, caps, length, preparsed, is_button);
}

NTSTATUS NTAPI HidP_GetButtonCaps(HIDP_REPORT_TYPE kind, PHIDP_BUTTON_CAPS caps, PUSHORT length, PHIDP_PREPARSED_DATA preparsed)
{
	return list_caps(kind, 0, 0, 0, caps, length, preparsed, is_button);
}

NTSTATUS NTAPI HidP_GetSpecificValueCaps(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, PHIDP_VALUE_CAPS caps, PUSHORT length, PHIDP_PREPARSED_DATA preparsed)
{
	return list_caps(kind, page, collection, usage, caps, length, preparsed, 0);
}

NTSTATUS NTAPI HidP_GetValueCaps(HIDP_REPORT_TYPE kind, PHIDP_VALUE_CAPS caps, PUSHORT length, PHIDP_PREPARSED_DATA preparsed)
{
	return list_caps(kind, 0, 0, 0, caps, length, preparsed, 0);
}

NTSTATUS NTAPI HidP_InitializeReportForID(HIDP_REPORT_TYPE kind, UCHAR number, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	const struct preparsed *data = parsed(preparsed);
	const NTSTATUS status = check(data, kind, report, length);
	const struct control *control;
	ULONG count;
	BOOL found = FALSE;
	if (status != HIDP_STATUS_SUCCESS)
		return status;
	for (control = controls_of(data, kind, &count); count--; ++control) {
		if (control->report != number)
			continue;
		if (!found)
			memset(report, 0, length);
		found = TRUE;
		report[0] = (char)number;
		/* A value with a position of rest starts there, outside its range. */
		if (!(control->flags & is_button) && control->range[0] & 1)
			for (ULONG place = 0; place < control->count; ++place)
				put_bits(report, first_bit(control) + place * control->size, control->size, control->range[1] > 0 ? 0 : ~0u);
	}
	return found ? HIDP_STATUS_SUCCESS : HIDP_STATUS_REPORT_DOES_NOT_EXIST;
}

/* The value of a usage among the controls that match, the ones in this report; what is wrong when there is none. */
static const struct control *find_value(const struct preparsed *data, HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, const char *report, NTSTATUS *status)
{
	const struct control *control;
	ULONG count;
	*status = HIDP_STATUS_USAGE_NOT_FOUND;
	for (control = controls_of(data, kind, &count); count--; ++control) {
		if (control->flags & is_button || !matches(control, page, collection, usage))
			continue;
		*status = HIDP_STATUS_INCOMPATIBLE_REPORT_ID;
		if (control->report != (UCHAR)report[0])
			continue;
		*status = HIDP_STATUS_SUCCESS;
		return control;
	}
	return NULL;
}

static ULONG value_bit(const struct control *control, USAGE usage)
{
	return first_bit(control) + (control->flags & is_range ? usage - control->usage_low : 0) * control->size;
}

NTSTATUS NTAPI HidP_GetUsageValue(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, PULONG value, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, length);
	const struct control *control;
	if (status != HIDP_STATUS_SUCCESS || !(control = find_value(data, kind, page, collection, usage, report, &status)))
		return status;
	if (!(control->flags & is_range) && control->count > 1)
		return HIDP_STATUS_IS_VALUE_ARRAY;
	*value = get_bits(report, value_bit(control, usage), control->size);
	return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_SetUsageValue(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, ULONG value, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, length);
	const struct control *control;
	if (status != HIDP_STATUS_SUCCESS || !(control = find_value(data, kind, page, collection, usage, report, &status)))
		return status;
	if (!(control->flags & is_range) && control->count > 1)
		return HIDP_STATUS_IS_VALUE_ARRAY;
	put_bits(report, value_bit(control, usage), control->size, value);
	return HIDP_STATUS_SUCCESS;
}

/* A value below zero fills only its own bits. */
static LONG signed_value(const struct control *control, ULONG value)
{
	if (control->range[1] < 0 && control->size < 32 && value >> (control->size - 1) & 1)
		value |= ~0u << control->size;
	return (LONG)value;
}

NTSTATUS NTAPI HidP_GetScaledUsageValue(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, PLONG value, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, length);
	const struct control *control;
	LONG low, high, logical;
	if (status != HIDP_STATUS_SUCCESS || !(control = find_value(data, kind, page, collection, usage, report, &status)))
		return status;
	if (!(control->flags & is_range) && control->count > 1)
		return HIDP_STATUS_IS_VALUE_ARRAY;
	logical = signed_value(control, get_bits(report, value_bit(control, usage), control->size));
	low = control->range[3];
	high = control->range[4];
	*value = 0;
	/* Without a physical range the logical one counts. */
	if (!low && !high)
		low = control->range[1], high = control->range[2];
	if (control->range[2] <= control->range[1] || high <= low)
		return HIDP_STATUS_BAD_LOG_PHY_VALUES;
	if (logical < control->range[1] || logical > control->range[2])
		return control->range[0] & 1 ? HIDP_STATUS_NULL : HIDP_STATUS_VALUE_OUT_OF_RANGE;
	*value = (LONG)(((LONGLONG)logical - control->range[1]) * ((LONGLONG)high - low) / ((LONGLONG)control->range[2] - control->range[1]) + low);
	return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_SetScaledUsageValue(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, LONG value, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, length);
	const struct control *control;
	LONG low, high;
	if (status != HIDP_STATUS_SUCCESS || !(control = find_value(data, kind, page, collection, usage, report, &status)))
		return status;
	low = control->range[3];
	high = control->range[4];
	if (!low && !high)
		low = control->range[1], high = control->range[2];
	if (control->range[2] <= control->range[1] || high <= low)
		return HIDP_STATUS_BAD_LOG_PHY_VALUES;
	if (value < low || value > high)
		return HIDP_STATUS_VALUE_OUT_OF_RANGE;
	value = (LONG)(((LONGLONG)value - low) * ((LONGLONG)control->range[2] - control->range[1]) / ((LONGLONG)high - low) + control->range[1]);
	put_bits(report, value_bit(control, usage), control->size, (ULONG)value);
	return HIDP_STATUS_SUCCESS;
}

/* The values of a usage that has several, packed as they are in the report. */
static NTSTATUS value_array(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, char *values, USHORT size, PHIDP_PREPARSED_DATA preparsed, char *report, ULONG length, BOOL set)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, length);
	const struct control *control;
	if (status != HIDP_STATUS_SUCCESS || !(control = find_value(data, kind, page, collection, usage, report, &status)))
		return status;
	if (control->flags & is_range || control->count < 2)
		return HIDP_STATUS_NOT_VALUE_ARRAY;
	if (size * 8u < control->bits)
		return HIDP_STATUS_BUFFER_TOO_SMALL;
	for (ULONG bit = 0; bit < control->bits; ++bit)
		if (set)
			put_bits(report, first_bit(control) + bit, 1, get_bits(values, bit, 1));
		else
			put_bits(values, bit, 1, get_bits(report, first_bit(control) + bit, 1));
	return HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetUsageValueArray(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, PCHAR values, USHORT size, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	return value_array(kind, page, collection, usage, values, size, preparsed, report, length, FALSE);
}

NTSTATUS NTAPI HidP_SetUsageValueArray(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, PCHAR values, USHORT size, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG length)
{
	return value_array(kind, page, collection, usage, values, size, preparsed, report, length, TRUE);
}

/* The buttons that are pressed, with their pages when the caller wants them. */
static NTSTATUS pressed(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE *list, USAGE_AND_PAGE *pairs, ULONG *length, PHIDP_PREPARSED_DATA preparsed, const char *report, ULONG size)
{
	const struct preparsed *data = parsed(preparsed);
	const NTSTATUS status = check(data, kind, report, size);
	const struct control *control;
	const ULONG room = *length;
	ULONG count;
	BOOL known = FALSE, here = FALSE;
	if (status != HIDP_STATUS_SUCCESS)
		return status;
	*length = 0;
	for (control = controls_of(data, kind, &count); count--; ++control) {
		if (!(control->flags & is_button) || !matches(control, page, collection, 0))
			continue;
		known = TRUE;
		if (control->report != (UCHAR)report[0])
			continue;
		here = TRUE;
		for (ULONG place = 0; place < control->count; ++place) {
			const USAGE usage = control->flags & is_array ? array_usage(control, report, place) :
				get_bits(report, first_bit(control) + place * control->size, control->size) ? (USAGE)(control->usage_low + (control->flags & is_range ? place : 0)) : 0;
			if (!usage)
				continue;
			if (*length < room && pairs) {
				pairs[*length].Usage = usage;
				pairs[*length].UsagePage = control->page;
			} else if (*length < room) {
				list[*length] = usage;
			}
			++*length;
		}
	}
	return !known ? HIDP_STATUS_USAGE_NOT_FOUND : !here ? HIDP_STATUS_INCOMPATIBLE_REPORT_ID : *length > room ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_GetUsages(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, PUSAGE list, PULONG length, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG size)
{
	return pressed(kind, page, collection, list, NULL, length, preparsed, report, size);
}

NTSTATUS NTAPI HidP_GetUsagesEx(HIDP_REPORT_TYPE kind, USHORT collection, PUSAGE_AND_PAGE list, ULONG *length, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG size)
{
	return pressed(kind, 0, collection, NULL, list, length, preparsed, report, size);
}

ULONG NTAPI HidP_MaxUsageListLength(HIDP_REPORT_TYPE kind, USAGE page, PHIDP_PREPARSED_DATA preparsed)
{
	const struct preparsed *data = parsed(preparsed);
	const struct control *control;
	ULONG count, most = 0;
	if (check(data, kind, NULL, 0) != HIDP_STATUS_SUCCESS)
		return 0;
	for (control = controls_of(data, kind, &count); count--; ++control)
		if (control->flags & is_button && matches(control, page, 0, 0))
			most += control->count;
	return most;
}

/* Presses a button or lets it go. */
static NTSTATUS change_usage(const struct preparsed *data, HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, USAGE usage, char *report, BOOL set)
{
	const struct control *control;
	NTSTATUS status = HIDP_STATUS_USAGE_NOT_FOUND;
	ULONG count;
	for (control = controls_of(data, kind, &count); count--; ++control) {
		const ULONG start = first_bit(control);
		if (!(control->flags & is_button) || !matches(control, page, collection, usage))
			continue;
		if (control->report != (UCHAR)report[0]) {
			status = HIDP_STATUS_INCOMPATIBLE_REPORT_ID;
			continue;
		}
		if (!(control->flags & is_array)) {
			put_bits(report, start + (usage - control->usage_low) * control->size, control->size, set);
			return HIDP_STATUS_SUCCESS;
		}
		/* An array takes the button in a free place, and has it in one of them to let go. */
		for (ULONG place = 0; place < control->count; ++place) {
			const USAGE held = array_usage(control, report, place);
			if (held == usage && set)
				return HIDP_STATUS_SUCCESS;
			if (held == (set ? 0 : usage)) {
				put_bits(report, start + place * control->size, control->size, set ? (ULONG)(usage - control->usage_low + control->range[0]) : 0);
				return HIDP_STATUS_SUCCESS;
			}
		}
		return set ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_BUTTON_NOT_PRESSED;
	}
	return status;
}

static NTSTATUS change_usages(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, const USAGE *list, ULONG *length, PHIDP_PREPARSED_DATA preparsed, char *report, ULONG size, BOOL set)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, size);
	for (ULONG index = 0; status == HIDP_STATUS_SUCCESS && index < *length; ++index) {
		status = change_usage(data, kind, page, collection, list[index], report, set);
		/* How many were done before the one that could not be. */
		if (status != HIDP_STATUS_SUCCESS)
			*length = index;
	}
	return status;
}

NTSTATUS NTAPI HidP_SetUsages(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, PUSAGE list, PULONG length, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG size)
{
	return change_usages(kind, page, collection, list, length, preparsed, report, size, TRUE);
}

NTSTATUS NTAPI HidP_UnsetUsages(HIDP_REPORT_TYPE kind, USAGE page, USHORT collection, PUSAGE list, PULONG length, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG size)
{
	return change_usages(kind, page, collection, list, length, preparsed, report, size, FALSE);
}

static BOOL holds(const USAGE *list, ULONG length, USAGE usage)
{
	for (ULONG index = 0; index < length && list[index]; ++index)
		if (list[index] == usage)
			return TRUE;
	return FALSE;
}

NTSTATUS NTAPI HidP_UsageListDifference(PUSAGE before, PUSAGE now, PUSAGE released, PUSAGE made, ULONG length)
{
	ULONG gone = 0, come = 0;
	for (ULONG index = 0; index < length && before[index]; ++index)
		if (!holds(now, length, before[index]))
			released[gone++] = before[index];
	for (ULONG index = 0; index < length && now[index]; ++index)
		if (!holds(before, length, now[index]))
			made[come++] = now[index];
	while (gone < length)
		released[gone++] = 0;
	while (come < length)
		made[come++] = 0;
	return HIDP_STATUS_SUCCESS;
}

ULONG NTAPI HidP_MaxDataListLength(HIDP_REPORT_TYPE kind, PHIDP_PREPARSED_DATA preparsed)
{
	const struct preparsed *data = parsed(preparsed);
	const struct control *control;
	ULONG count, most = 0;
	if (check(data, kind, NULL, 0) != HIDP_STATUS_SUCCESS)
		return 0;
	for (control = controls_of(data, kind, &count); count--; ++control)
		most += control->flags & is_button ? control->count : usages(control);
	return most;
}

/* The pressed buttons and all values of a report, by their numbers. */
NTSTATUS NTAPI HidP_GetData(HIDP_REPORT_TYPE kind, PHIDP_DATA list, PULONG length, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG size)
{
	const struct preparsed *data = parsed(preparsed);
	const NTSTATUS status = check(data, kind, report, size);
	const struct control *control;
	const ULONG room = *length;
	ULONG count;
	if (status != HIDP_STATUS_SUCCESS)
		return status;
	*length = 0;
	for (control = controls_of(data, kind, &count); count--; ++control) {
		const BOOL button = control->flags & is_button, several = control->flags & (is_range | is_array);
		/* A usage with several values is no single datum. */
		if (control->report != (UCHAR)report[0] || (!button && !several && control->count > 1))
			continue;
		for (ULONG place = 0; place < control->count; ++place) {
			const USAGE usage = control->flags & is_array ? array_usage(control, report, place) : (USAGE)(control->usage_low + (several ? place : 0));
			const ULONG value = control->flags & is_array ? usage != 0 : get_bits(report, first_bit(control) + place * control->size, control->size);
			if (button && !value)
				continue;
			if (*length < room) {
				memset(&list[*length], 0, sizeof *list);
				list[*length].DataIndex = (USHORT)(control->data_low + usage - control->usage_low);
				if (button)
					list[*length].On = TRUE;
				else
					list[*length].RawValue = value;
			}
			++*length;
		}
	}
	return *length > room ? HIDP_STATUS_BUFFER_TOO_SMALL : HIDP_STATUS_SUCCESS;
}

NTSTATUS NTAPI HidP_SetData(HIDP_REPORT_TYPE kind, PHIDP_DATA list, PULONG length, PHIDP_PREPARSED_DATA preparsed, PCHAR report, ULONG size)
{
	const struct preparsed *data = parsed(preparsed);
	NTSTATUS status = check(data, kind, report, size);
	for (ULONG index = 0; status == HIDP_STATUS_SUCCESS && index < *length; ++index) {
		ULONG count;
		const struct control *control = controls_of(data, kind, &count);
		while (count && (list[index].DataIndex < control->data_low || list[index].DataIndex > control->data_high))
			--count, ++control;
		if (!count) {
			status = HIDP_STATUS_DATA_INDEX_NOT_FOUND;
		} else if (control->report != (UCHAR)report[0]) {
			status = HIDP_STATUS_INCOMPATIBLE_REPORT_ID;
		} else {
			const USAGE usage = (USAGE)(control->usage_low + list[index].DataIndex - control->data_low);
			if (control->flags & is_button)
				status = change_usage(data, kind, control->page, control->collection, usage, report, list[index].On);
			else if (control->count > 1 && !(control->flags & is_range))
				status = HIDP_STATUS_IS_VALUE_ARRAY;
			else
				put_bits(report, value_bit(control, usage), control->size, list[index].RawValue);
		}
		if (status != HIDP_STATUS_SUCCESS)
			*length = index;
	}
	return status;
}

/* The reader keeps no items it does not know, so no control has any. */
NTSTATUS NTAPI HidP_GetExtendedAttributes(HIDP_REPORT_TYPE kind, USHORT index, PHIDP_PREPARSED_DATA preparsed, PHIDP_EXTENDED_ATTRIBUTES attributes, PULONG length)
{
	const struct preparsed *data = parsed(preparsed);
	const NTSTATUS status = check(data, kind, NULL, 0);
	const ULONG room = *length;
	if (status != HIDP_STATUS_SUCCESS)
		return status;
	*length = FIELD_OFFSET(HIDP_EXTENDED_ATTRIBUTES, Data);
	if (room < *length)
		return HIDP_STATUS_BUFFER_TOO_SMALL;
	memset(attributes, 0, *length);
	return HIDP_STATUS_SUCCESS;
}

/* The keyboard is no HID device here, and its keys come as messages. */
NTSTATUS NTAPI HidP_TranslateUsagesToI8042ScanCodes(PUSAGE list, ULONG length, HIDP_KEYBOARD_DIRECTION direction, PHIDP_KEYBOARD_MODIFIER_STATE state, PHIDP_INSERT_SCANCODES insert, PVOID context)
{
	return HIDP_STATUS_I8042_TRANS_UNKNOWN;
}
