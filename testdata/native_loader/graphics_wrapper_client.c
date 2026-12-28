#include <windows.h>

static int check(const char *path, const char *name, const char *system_path, const char *symbol)
{
	char file[MAX_PATH];
	HMODULE wrapper = LoadLibraryA(path);
	if (!wrapper || !GetProcAddress(wrapper, symbol))
		return 1;
	if (GetModuleHandleA(system_path))
		return 2;
	HMODULE system = LoadLibraryA(system_path);
	if (!system || system == wrapper || !GetProcAddress(system, symbol))
		return 3;
	if (LoadLibraryA(system_path) != system || GetModuleHandleA(system_path) != system)
		return 4;
	if (!GetModuleFileNameA(system, file, sizeof(file)) || lstrcmpiA(file, system_path))
		return 5;
	if (LoadLibraryA(name) != wrapper || GetModuleHandleA(name) != wrapper)
		return 6;
	return 0;
}

int raven_entry(void)
{
	int result = check("local\\dxgi.dll", "dxgi.dll", "C:\\Windows\\System32\\dxgi.dll", "CreateDXGIFactory1");
	if (result)
		return result;
	result = check("local\\d3d11.dll", "d3d11.dll", "C:\\Windows\\System32\\d3d11.dll", "D3D11CreateDevice");
	return result ? result + 10 : 0;
}
