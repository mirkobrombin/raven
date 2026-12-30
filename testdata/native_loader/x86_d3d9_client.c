// Without a Direct3D library there is no adapter: the system's d3d9.dll is there and says so, and a program draws by itself. Returns 0, or the
// number of the check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>

typedef IDirect3D9 *(WINAPI *create_function)(UINT);
typedef HRESULT (WINAPI *create_ex_function)(UINT, IDirect3D9Ex **);

int raven_entry(void)
{
	HMODULE library = LoadLibraryA("d3d9.dll");
	if (!library)
		return 1;
	create_function create = (create_function)GetProcAddress(library, "Direct3DCreate9");
	create_ex_function create_ex = (create_ex_function)GetProcAddress(library, "Direct3DCreate9Ex");
	if (!create || !create_ex)
		return 2;
	if (create(D3D_SDK_VERSION))
		return 3;
	IDirect3D9Ex *direct3d = (IDirect3D9Ex *)&library;
	if (create_ex(D3D_SDK_VERSION, &direct3d) != D3DERR_NOTAVAILABLE || direct3d)
		return 4;
	return 0;
}
