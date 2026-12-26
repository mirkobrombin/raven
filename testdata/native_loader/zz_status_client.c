#include "measured_lines.h"

/* Runs of statuses and the errors they stand for: one line for each run of equal answers but for 317, which stands for none. */
void raven_entry(void)
{
	ULONG (WINAPI *error_of)(LONG) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlNtStatusToDosErrorNoTeb");
	static const UINT tops[] = {0, 0x40000000, 0x80000000, 0xc0000000};
	for (int top = 0; top < 4; ++top)
		for (UINT facility = 0; facility < 0x100; ++facility) {
			UINT start = 0, last = 317;
			for (UINT code = 0; code <= 0x10000; ++code) {
				const UINT status = tops[top] | facility << 16 | code, error = code == 0x10000 ? 317 : error_of((LONG)status);
				/* Each status of a run that counts up is told by itself. */
				if (error == last) continue;
				if (last != 317) note("%x %x %u\n", start, tops[top] | facility << 16 | (code - 1), last);
				start = status;
				last = error;
			}
		}
	static const UINT odd[] = {0x80070005, 0xc0070005, 0x10000000, 0x20000000, 0xe0000001, 0xd0000005, 0xc0010001, 0x00010000, 0xffffffff, 0x80004005, 0xc0ff0005, 0xd0000034, 0xf0000034, 0x90000005};
	for (int at = 0; at < 14; ++at) note("odd %x %u\n", odd[at], (UINT)error_of((LONG)odd[at]));
	measured_end();
}
