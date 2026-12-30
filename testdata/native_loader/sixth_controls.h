#ifndef SIXTH_CONTROLS_H
#define SIXTH_CONTROLS_H

#include <windows.h>

/* The sixth version of the controls, which a program asks for in its manifest. */
static inline HANDLE sixth_version(void)
{
	static const char text[] = "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\"><dependency><dependentAssembly>"
		"<assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" processorArchitecture=\"*\" "
		"publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/></dependentAssembly></dependency></assembly>";
	WCHAR directory[MAX_PATH], path[MAX_PATH];
	DWORD written;
	if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"six", 0, path))
		return INVALID_HANDLE_VALUE;
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, text, sizeof(text) - 1, &written, NULL);
	CloseHandle(file);
	ACTCTXW context = {sizeof(context)};
	context.lpSource = path;
	HANDLE made = CreateActCtxW(&context);
	DeleteFileW(path);
	return made;
}

#endif
