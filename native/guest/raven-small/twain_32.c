/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* twain_32.dll and twaindsm.dll: the manager between programs and scanners. It answers as one with no scanner installed. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

/* The names of the TWAIN specification for what is asked, and for the answers. */
enum {
	GROUP_CONTROL = 1,
	DATA_IDENTITY = 3,
	DATA_PARENT = 4,
	DATA_STATUS = 8,
	DATA_ENTRY_POINT = 0x403,
	MESSAGE_GET = 1,
	MESSAGE_GET_FIRST = 4,
	MESSAGE_GET_NEXT = 5,
	MESSAGE_OPEN_MANAGER = 0x301,
	MESSAGE_CLOSE_MANAGER = 0x302,
	MESSAGE_USER_SELECT = 0x403,
	ANSWER_SUCCESS = 0,
	ANSWER_FAILURE = 1,
	ANSWER_CANCEL = 3,
	ANSWER_END_OF_LIST = 7,
	STATUS_SUCCESS = 0,
	STATUS_BUMMER = 1,
	STATUS_NO_SOURCE = 3,
	STATUS_BAD_PROTOCOL = 9,
	STATUS_SEQUENCE = 11
};

/* The specification's structures are packed by two bytes; an identity begins with the number the manager gives it. */
typedef struct {
	WORD code, data;
} status;

static WORD last;
static BOOL opened;

static WORD fail(WORD code)
{
	last = code;
	return ANSWER_FAILURE;
}

EXPORT WORD WINAPI DSM_Entry(void *origin, void *source, DWORD group, WORD data, WORD message, void *memory)
{
	const DWORD one = 1;
	if (group == GROUP_CONTROL && data == DATA_STATUS && message == MESSAGE_GET) {
		if (!memory)
			return fail(STATUS_BUMMER);
		*(status *)memory = (status){last, 0};
		last = STATUS_SUCCESS;
		return ANSWER_SUCCESS;
	}
	last = STATUS_SUCCESS;
	if (group != GROUP_CONTROL)
		return fail(opened ? STATUS_NO_SOURCE : STATUS_SEQUENCE);
	if (data == DATA_PARENT) {
		if (message == MESSAGE_OPEN_MANAGER ? opened : !opened)
			return fail(STATUS_SEQUENCE);
		if (message != MESSAGE_OPEN_MANAGER && message != MESSAGE_CLOSE_MANAGER)
			return fail(STATUS_BAD_PROTOCOL);
		opened = message == MESSAGE_OPEN_MANAGER;
		if (opened && origin)
			memcpy(origin, &one, sizeof one);
		return ANSWER_SUCCESS;
	}
	if (!opened)
		return fail(STATUS_SEQUENCE);
	if (data != DATA_IDENTITY)
		return fail(data == DATA_ENTRY_POINT ? STATUS_BAD_PROTOCOL : STATUS_NO_SOURCE);
	switch (message) {
	case MESSAGE_GET_FIRST:
	case MESSAGE_GET_NEXT:
		last = STATUS_NO_SOURCE;
		return ANSWER_END_OF_LIST;
	case MESSAGE_USER_SELECT:
		MessageBoxW(NULL, L"There is no scanner or camera on this computer.", L"Select Source", MB_OK | MB_ICONINFORMATION);
		return ANSWER_CANCEL;
	default:
		return fail(STATUS_NO_SOURCE);
	}
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
