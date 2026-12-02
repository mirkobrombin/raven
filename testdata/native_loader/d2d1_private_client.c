// The interface of the Direct2D factory Windows does not document that the compositor of the Windows App SDK asks a multithreaded
// factory for: it answers, takes a flag through its fourth method, and leads back to the same factory, which it keeps alive. The exit
// code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef struct object object;
struct object {
	void **table;
};

typedef HRESULT (WINAPI *create_function)(int, const GUID *, const void *, object **);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef ULONG (WINAPI *count_method)(object *);
typedef HRESULT (WINAPI *flag_method)(object *, BOOL);

static const GUID factory_iid = {0x06152247, 0x6f50, 0x465a, {0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07}};
static const GUID private_iid = {0x6f72c0a2, 0x6db7, 0x46e9, {0x9b, 0x62, 0xb5, 0x8a, 0x23, 0xf4, 0x92, 0x8b}};
static const GUID unknown_iid = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

int raven_entry(void)
{
	create_function create = (create_function)GetProcAddress(LoadLibraryW(L"d2d1.dll"), "D2D1CreateFactory");
	object *factory = NULL, *face = NULL, *back = NULL, *same = NULL;
	if (!create || create(1, &factory_iid, NULL, &factory) != S_OK)
		return 1;
	if (((query_method)factory->table[0])(factory, &private_iid, (void **)&face) != S_OK || !face || face == factory)
		return 2;
	if (((flag_method)face->table[6])(face, FALSE) != S_OK || ((flag_method)face->table[6])(face, TRUE) != S_OK)
		return 3;
	if (((query_method)face->table[0])(face, &factory_iid, (void **)&back) != S_OK || back != factory)
		return 4;
	if (((query_method)face->table[0])(face, &unknown_iid, (void **)&same) != S_OK || same != factory)
		return 5;
	((count_method)same->table[2])(same);
	((count_method)back->table[2])(back);
	((count_method)factory->table[2])(factory);
	if (((count_method)face->table[1])(face) != 2 || ((count_method)face->table[2])(face) != 1)
		return 6;
	((count_method)face->table[2])(face);
	return 0;
}
