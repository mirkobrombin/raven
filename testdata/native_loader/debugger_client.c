#include <windows.h>

// Whether a debugger is reported: the entry returns what IsDebuggerPresent says.
int raven_entry(void)
{
	return IsDebuggerPresent() ? 1 : 0;
}
