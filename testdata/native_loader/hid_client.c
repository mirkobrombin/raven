/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What hid.dll says of a gamepad's reports, by the preparsed data of a made-up one, and of a device that is not there. */
#include <windows.h>
#include <hidsdi.h>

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
	USHORT strings[2], designators[2], data_low, data_high;
	LONG range[5];
	ULONG units, exponent;
};

/* An axis from -128 to 127 that means 0 to 1000, a hat with a rest position, eight buttons, and an output of three equal bytes. */
static struct {
	char magic[8];
	USAGE usage, page;
	USHORT reserved[2];
	USHORT kinds[3][4];
	USHORT collections_at, collections;
	struct control controls[4];
	USAGE link_usage, link_page;
	USHORT links[4];
	ULONG type;
} pad = {{'H', 'i', 'd', 'P', ' ', 'K', 'D', 'R'}, 5, 1, {0}, {{0, 3, 3, 4}, {3, 1, 4, 4}, {4, 0, 4, 0}}, 4 * 104, 1, {
	{1, 1, 0, 8, 1, 1, 8, 2, 2, 0, 1, 5, 8, {0}, {0}, 0x30, 0x30, {0}, {0}, 0, 0, {0, -128, 127, 0, 1000}},
	{1, 1, 0, 4, 1, 2, 4, 0x42, 3, 0, 1, 5, 8, {0}, {0}, 0x39, 0x39, {0}, {0}, 1, 1, {1, 0, 7, 0, 315}},
	{9, 1, 4, 1, 8, 2, 8, 2, 4, 0, 1, 5, 0x1c, {0}, {0}, 1, 8, {0}, {0}, 2, 9, {0, 1}},
	{0xff00, 1, 0, 8, 3, 1, 24, 2, 4, 0, 1, 5, 8, {0}, {0}, 0x20, 0x20, {0}, {0}, 0, 0, {0, 0, 255}}}, 5, 1, {0}, 1};

static UINT try_values(PHIDP_PREPARSED_DATA data)
{
	HIDP_VALUE_CAPS values[4];
	USHORT count = 4;
	char report[4] = {1, (char)0x80, 0x03, 0};
	ULONG value;
	LONG scaled;
	if (HidP_GetValueCaps(HidP_Input, values, &count, data) != HIDP_STATUS_SUCCESS || count != 2 || values[0].LogicalMin != -128 || values[0].PhysicalMax != 1000 || values[1].NotRange.Usage != 0x39 ||
		!values[1].HasNull || values[1].BitSize != 4)
		return 10;
	count = 1;
	if (HidP_GetSpecificValueCaps(HidP_Input, 1, 0, 0x30, values, &count, data) != HIDP_STATUS_SUCCESS || count != 1 || HidP_GetSpecificValueCaps(HidP_Input, 1, 0, 0x31, values, &count, data) != HIDP_STATUS_USAGE_NOT_FOUND)
		return 11;
	if (HidP_GetUsageValue(HidP_Input, 1, 0, 0x30, &value, data, report, 4) != HIDP_STATUS_SUCCESS || value != 0x80 || HidP_GetUsageValue(HidP_Input, 1, 0, 0x39, &value, data, report, 4) != HIDP_STATUS_SUCCESS || value != 3)
		return 12;
	if (HidP_GetScaledUsageValue(HidP_Input, 1, 0, 0x30, &scaled, data, report, 4) != HIDP_STATUS_SUCCESS || scaled || HidP_GetScaledUsageValue(HidP_Input, 1, 0, 0x39, &scaled, data, report, 4) != HIDP_STATUS_SUCCESS || scaled != 135)
		return 13;
	report[2] = 0x0f;
	if (HidP_GetScaledUsageValue(HidP_Input, 1, 0, 0x39, &scaled, data, report, 4) != HIDP_STATUS_NULL)
		return 14;
	if (HidP_SetScaledUsageValue(HidP_Input, 1, 0, 0x30, 1000, data, report, 4) != HIDP_STATUS_SUCCESS || report[1] != 127 || HidP_SetScaledUsageValue(HidP_Input, 1, 0, 0x30, 1001, data, report, 4) != HIDP_STATUS_VALUE_OUT_OF_RANGE)
		return 15;
	if (HidP_GetUsageValue(HidP_Input, 1, 0, 0x30, &value, data, report, 3) != HIDP_STATUS_INVALID_REPORT_LENGTH)
		return 16;
	report[0] = 2;
	return HidP_GetUsageValue(HidP_Input, 1, 0, 0x30, &value, data, report, 4) != HIDP_STATUS_INCOMPATIBLE_REPORT_ID ? 17 : 0;
}

static UINT try_buttons(PHIDP_PREPARSED_DATA data)
{
	HIDP_BUTTON_CAPS caps;
	USHORT count = 1;
	/* Buttons 1 and 6: the row starts in the middle of the third byte. */
	char report[4] = {1, 0, 0x10, 0x02};
	USAGE list[8], released[8], made[8];
	ULONG length = 8;
	if (HidP_GetButtonCaps(HidP_Input, &caps, &count, data) != HIDP_STATUS_SUCCESS || count != 1 || !caps.IsRange || caps.Range.UsageMax != 8 || caps.Range.DataIndexMin != 2)
		return 20;
	if (HidP_MaxUsageListLength(HidP_Input, 9, data) != 8 || HidP_GetUsages(HidP_Input, 9, 0, list, &length, data, report, 4) != HIDP_STATUS_SUCCESS || length != 2 || list[0] != 1 || list[1] != 6)
		return 21;
	length = 1;
	if (HidP_GetUsages(HidP_Input, 9, 0, list, &length, data, report, 4) != HIDP_STATUS_BUFFER_TOO_SMALL || length != 2)
		return 22;
	list[0] = 8;
	length = 1;
	if (HidP_SetUsages(HidP_Input, 9, 0, list, &length, data, report, 4) != HIDP_STATUS_SUCCESS || report[3] != 0x0a)
		return 23;
	list[0] = 1;
	if (HidP_UnsetUsages(HidP_Input, 9, 0, list, &length, data, report, 4) != HIDP_STATUS_SUCCESS || report[2])
		return 24;
	{
		USAGE before[8] = {1, 2}, now[8] = {2, 3};
		if (HidP_UsageListDifference(before, now, released, made, 8) != HIDP_STATUS_SUCCESS || released[0] != 1 || released[1] || made[0] != 3 || made[1])
			return 25;
	}
	return 0;
}

static UINT try_data(PHIDP_PREPARSED_DATA data)
{
	HIDP_DATA list[10];
	ULONG length = 10;
	char report[4] = {1, 5, 0x12, 0}, output[4], bytes[3] = {7, 8, 9}, back[3];
	if (HidP_MaxDataListLength(HidP_Input, data) != 10 || HidP_GetData(HidP_Input, list, &length, data, report, 4) != HIDP_STATUS_SUCCESS || length != 3 || list[0].RawValue != 5 || list[1].RawValue != 2 ||
		list[2].DataIndex != 2 || !list[2].On)
		return 30;
	length = 1;
	list[0].DataIndex = 9;
	list[0].On = TRUE;
	if (HidP_SetData(HidP_Input, list, &length, data, report, 4) != HIDP_STATUS_SUCCESS || report[3] != 0x08)
		return 31;
	if (HidP_InitializeReportForID(HidP_Output, 1, data, output, 4) != HIDP_STATUS_SUCCESS || output[0] != 1 || output[3] || HidP_InitializeReportForID(HidP_Output, 9, data, output, 4) != HIDP_STATUS_REPORT_DOES_NOT_EXIST)
		return 32;
	if (HidP_SetUsageValueArray(HidP_Output, 0xff00, 0, 0x20, bytes, 3, data, output, 4) != HIDP_STATUS_SUCCESS || output[1] != 7 || output[3] != 9)
		return 33;
	if (HidP_GetUsageValueArray(HidP_Output, 0xff00, 0, 0x20, back, 3, data, output, 4) != HIDP_STATUS_SUCCESS || back[1] != 8)
		return 34;
	return HidP_GetUsageValueArray(HidP_Input, 1, 0, 0x30, back, 3, data, report, 4) != HIDP_STATUS_NOT_VALUE_ARRAY ? 35 : 0;
}

int raven_entry(void)
{
	const PHIDP_PREPARSED_DATA data = (PHIDP_PREPARSED_DATA)&pad;
	static const WCHAR missing[] = L"\\\\?\\HID#VID_0001&PID_0001#1&0&0#{4d1e55b2-f16f-11cf-88cb-001111000030}";
	HIDP_LINK_COLLECTION_NODE node;
	HIDD_ATTRIBUTES attributes;
	HIDP_CAPS caps;
	HANDLE file;
	GUID guid;
	ULONG count = 1;
	UINT failed;
	HidD_GetHidGuid(&guid);
	if (guid.Data1 != 0x4d1e55b2 || guid.Data4[7] != 0x30)
		return 1;
	if (HidP_GetCaps(data, &caps) != HIDP_STATUS_SUCCESS || caps.Usage != 5 || caps.InputReportByteLength != 4 || caps.NumberInputButtonCaps != 1 || caps.NumberInputValueCaps != 2 || caps.NumberInputDataIndices != 10 ||
		caps.NumberOutputValueCaps != 1 || caps.NumberFeatureValueCaps)
		return 2;
	if (HidP_GetCaps((PHIDP_PREPARSED_DATA)&guid, &caps) != HIDP_STATUS_INVALID_PREPARSED_DATA)
		return 3;
	if (HidP_GetLinkCollectionNodes(&node, &count, data) != HIDP_STATUS_SUCCESS || count != 1 || node.LinkUsage != 5 || node.CollectionType != 1)
		return 4;
	if ((failed = try_values(data)) || (failed = try_buttons(data)) || (failed = try_data(data)))
		return failed;
	if (CreateFileW(missing, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL) != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_NOT_FOUND)
		return 40;
	file = CreateFileW(L"NUL", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE || HidD_GetAttributes(file, &attributes))
		return 41;
	CloseHandle(file);
	return 0;
}
