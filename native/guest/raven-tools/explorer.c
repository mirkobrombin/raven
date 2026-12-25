/* explorer.exe: EXPLORER [/N] [/E] [,folder] [/ROOT,folder] [/SELECT,file] or a file or an address, which programs show a folder or open a page with. What
   it is given goes to what opens such things on the desktop, and the program ends with 1, as Explorer does. */

#include "tool.h"
#include <shellapi.h>

int raven_tool_entry(void)
{
	const WCHAR *line = GetCommandLineW();
	WCHAR *what, folder[MAX_PATH];
	BOOL quoted = FALSE, select = FALSE;
	DWORD size;
	start_tool();
	for (; *line && (quoted || !blank(*line)); ++line)
		if (*line == L'"')
			quoted = !quoted;
	for (;;) {
		while (blank(*line) || *line == L',')
			++line;
		if (*line != L'/')
			break;
		if (starts(line, L"/SELECT"))
			select = TRUE;
		while (*line && *line != L',' && !blank(*line))
			++line;
	}
	if (*line == L'"')
		for (size = 0, ++line; line[size] && line[size] != L'"'; ++size)
			;
	else
		for (size = length(line); size && blank(line[size - 1]); --size)
			;
	what = duplicate(line, size);
	if (!size) {
		ExpandEnvironmentStringsW(L"%USERPROFILE%", folder, MAX_PATH);
		what = folder;
	}
	/* The folder a file is in stands for the file. */
	if (select && !is_folder(what)) {
		WCHAR *above, *name;
		split_path(full_path(what), &above, &name);
		what = above;
	}
	ShellExecuteW(NULL, NULL, what, NULL, NULL, SW_SHOWNORMAL);
	ExitProcess(1);
	return 0;
}
