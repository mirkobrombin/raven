/* winver.exe: the version of Windows programs see, in the box of ShellAbout. */

#include "tool.h"
#include <shellapi.h>

int raven_tool_entry(void)
{
	start_tool();
	ShellAboutW(NULL, L"Windows", NULL, NULL);
	ExitProcess(0);
	return 0;
}
