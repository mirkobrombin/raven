/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The file of a task ([MS-TSCH] 2.4), and running what it names. What runs is kept beside the settings of the scheduler, for other programs that look at the task. */
#include "mstask.h"

/* The version of Windows, and that of the format. */
#define PRODUCT 0x0a00
#define FORMAT 1
/* The part whose size is always the same, and where in the file the first string and the triggers are said to be. */
#define FIXED 0x44
#define FIRST_STRING 0x46
#define TRIGGER_SIZE 48
#define MOST_FILE 0x100000
#define KNOWN_FLAGS 0x7fff
/* What Windows adds to the flags of any task it writes. */
#define FILE_FLAGS 0x01800000

static const WCHAR running_key[] = L"Software\\Microsoft\\SchedulingAgent\\Running", accounts_key[] = L"Software\\Microsoft\\SchedulingAgent\\Accounts";

#pragma pack(push, 1)
typedef struct job_head {
	WORD product, format;
	GUID id;
	WORD strings, triggers, retries, retry_interval, idle_deadline, idle_wait;
	DWORD priority, longest, exit_code, status, flags;
	SYSTEMTIME last_run;
} job_head;
#pragma pack(pop)

typedef struct running {
	DWORD process;
	FILETIME since;
} running;

static const WCHAR *name_of(const WCHAR *path)
{
	const WCHAR *name = path;
	for (; *path; ++path)
		if (*path == '\\')
			name = path + 1;
	return name;
}

/* ---- the file ---- */

typedef struct source {
	const BYTE *at, *end;
	BOOL bad;
} source;

static const BYTE *take(source *from, SIZE_T size)
{
	const BYTE *const at = from->at;
	if (from->bad || (SIZE_T)(from->end - at) < size) {
		from->bad = TRUE;
		return NULL;
	}
	from->at += size;
	return at;
}
static WORD take_word(source *from)
{
	const BYTE *const at = take(from, 2);
	return at ? (WORD)(at[0] | at[1] << 8) : 0;
}
