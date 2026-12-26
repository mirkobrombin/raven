/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Reads and writes DirectX files with d3dxof.dll, and expects what the library of Windows answers. */
#include <initguid.h>
#include <windows.h>
#include <objbase.h>
#include <dxfile.h>

#define CHECK(condition) check(!!(condition), __LINE__)
#define NEED(condition) do { if (!check(!!(condition), __LINE__)) return; } while (0)
#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)

static int checks, failures;

static void say(const char *text)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
}

static BOOL check(BOOL fine, int line)
{
	char text[64];
	++checks;
	if (!fine) {
		++failures;
		wsprintfA(text, "FAIL at line %d\r\n", line);
		say(text);
	}
	return fine;
}

static const GUID item = {0x11111111, 0x1111, 0x1111, {1, 1, 1, 1, 1, 1, 1, 1}}, holder = {0x22222222, 0x2222, 0x2222, {2, 2, 2, 2, 2, 2, 2, 2}};
static const GUID given = {0x44444444, 0x4444, 0x4444, {4, 4, 4, 4, 4, 4, 4, 4}}, nothing;

static char templates[] = "xof 0302txt 0032\n"
	"template Item { <11111111-1111-1111-0101-010101010101> DWORD n; FLOAT f; array WORD w[n]; STRING s; }\n"
	"template Holder { <22222222-2222-2222-0202-020202020202> DWORD a; Item inner; DWORD b; [...] }\n";
static char objects[] = "xof 0302txt 0032\n"
	"template Late { <55555555-5555-5555-0505-050505050505> DWORD q; }\n"
	"Item one { <44444444-4444-4444-0404-040404040404> 2; 1.5; 7, 8; \"hello\"; }\n"
	"Holder two { 5; 1; 2.5; 9; \"in\";; 6;\n Item kid { 0; 0.5; \"k\"; }\n {one}\n { <44444444-4444-4444-0404-040404040404> }\n Late { 77; } }\n"
	"Item { 0; 3.0; \"\"; }\n";

/* What an object is, and that its name is this. */
static IDirectXFileData *data_named(IDirectXFileObject *object, const char *name)
{
	IDirectXFileData *data = NULL;
	char text[32] = "unset";
	DWORD size = sizeof text;
	CHECK(CALL(object, GetName, text, &size) == DXFILE_OK && !lstrcmpA(text, name) && size == (*name ? (DWORD)lstrlenA(name) + 1 : 0));
	CHECK(CALL(object, QueryInterface, &IID_IDirectXFileData, (void **)&data) == S_OK);
	return data;
}

static BOOL has(IDirectXFileData *data, const char *member, const void *expected, DWORD length)
{
	DWORD size = 0;
	BYTE *found = NULL;
	if (CALL(data, GetData, member, &size, (void **)&found) != DXFILE_OK || size != length)
		return FALSE;
	while (length--)
		if (found[length] != ((const BYTE *)expected)[length])
			return FALSE;
	return TRUE;
}

static BOOL has_text(IDirectXFileData *data, const char *member, const char *expected)
{
	DWORD size = 0;
	char **found = NULL;
	return CALL(data, GetData, member, &size, (void **)&found) == DXFILE_OK && size == sizeof *found && !lstrcmpA(*found, expected);
}

static void look_at_first(IDirectXFileData *one, BOOL has_id)
{
	const GUID *type = NULL;
	IDirectXFileObject *below;
	GUID id;
	DWORD size = 0;
	void *data;
	CHECK(CALL(one, GetType, &type) == DXFILE_OK && IsEqualGUID(type, &item));
	CHECK(CALL(one, GetId, &id) == DXFILE_OK && IsEqualGUID(&id, has_id ? &given : &nothing));
	CHECK(CALL(one, GetData, NULL, &size, &data) == DXFILE_OK && size == 12 + sizeof(char *));
	CHECK(has(one, "n", &(DWORD){2}, 4) && has(one, "f", &(float){1.5f}, 4) && has(one, "w", (WORD[]){7, 8}, 4) && has_text(one, "s", "hello"));
	CHECK(CALL(one, GetData, "none", &size, &data) == DXFILEERR_BADDATAREFERENCE);
	CHECK(CALL(one, GetData, "s", &size, NULL) == DXFILEERR_BADVALUE && CALL(one, GetData, NULL, NULL, &data) == DXFILEERR_BADVALUE);
	CHECK(CALL(one, GetNextObject, &below) == DXFILEERR_NOMOREOBJECTS);
}

static void reading(IDirectXFile *file)
{
	IDirectXFileEnumObject *all = NULL;
	IDirectXFileData *one, *two, *data;
	IDirectXFileDataReference *reference;
	IDirectXFileObject *below;
	DXFILELOADMEMORY memory = {objects, sizeof objects - 1};
	char text[32];
	DWORD size;
	NEED(CALL(file, CreateEnumObject, &memory, DXFILELOAD_FROMMEMORY, &all) == DXFILE_OK);
	NEED(CALL(all, GetNextDataObject, &one) == DXFILE_OK);
	look_at_first(one, TRUE);
	size = 1;
	CHECK(CALL(one, GetName, text, &size) == DXFILEERR_BADVALUE && CALL(one, GetName, NULL, &size) == DXFILE_OK && size == 4);
	CHECK(CALL(one, GetName, text, NULL) == DXFILEERR_BADVALUE);
	NEED(CALL(all, GetNextDataObject, &two) == DXFILE_OK);
	CHECK(has(two, "a", &(DWORD){5}, 4) && CALL(two, GetData, "inner", &size, (void **)&below) == DXFILE_OK && size == 10 + sizeof(char *));
	NEED(CALL(two, GetNextObject, &below) == DXFILE_OK);
	if ((data = data_named(below, "kid"))) {
		CHECK(has(data, "w", NULL, 0) && has_text(data, "s", "k"));
		CALL(data, Release);
	}
	CALL(below, Release);
	for (int turn = 0; turn < 2; ++turn) {
		NEED(CALL(two, GetNextObject, &below) == DXFILE_OK);
		CHECK(CALL(below, QueryInterface, &IID_IDirectXFileData, (void **)&data) == E_NOINTERFACE);
		size = sizeof text;
		CHECK(CALL(below, GetName, text, &size) == DXFILE_OK && !size && !*text);
		if (CHECK(CALL(below, QueryInterface, &IID_IDirectXFileDataReference, (void **)&reference) == S_OK)) {
			if (CHECK(CALL(reference, Resolve, &data) == DXFILE_OK)) {
				CHECK(has_text(data, "s", "hello"));
				CALL(data, Release);
			}
			CALL(reference, Release);
		}
		CALL(below, Release);
	}
	NEED(CALL(two, GetNextObject, &below) == DXFILE_OK);
	if ((data = data_named(below, ""))) {
		CHECK(has(data, "q", &(DWORD){77}, 4));
		CALL(data, Release);
	}
	CALL(below, Release);
	CHECK(CALL(two, GetNextObject, &below) == DXFILEERR_NOMOREOBJECTS);
	CALL(two, Release);
	CALL(one, Release);
	CHECK(CALL(all, GetNextDataObject, &one) == DXFILE_OK && !CALL(one, Release) + 1);
	CHECK(CALL(all, GetNextDataObject, &one) == DXFILEERR_NOMOREOBJECTS);
	CHECK(CALL(all, GetDataObjectByName, "kid", &one) == DXFILE_OK && has_text(one, "s", "k"));
	CALL(one, Release);
	CHECK(CALL(all, GetDataObjectById, &given, &one) == DXFILE_OK && has_text(one, "s", "hello"));
	CALL(one, Release);
	CHECK(CALL(all, GetDataObjectByName, "none", &one) == DXFILEERR_NOTFOUND && CALL(all, GetDataObjectById, &item, &one) == DXFILEERR_NOTFOUND);
	CHECK(!CALL(all, Release));
}

static HRESULT opened(IDirectXFile *file, const char *text, HRESULT *next)
{
	DXFILELOADMEMORY memory = {(void *)text, lstrlenA(text)};
	IDirectXFileEnumObject *all = NULL;
	IDirectXFileData *data = NULL;
	const HRESULT result = CALL(file, CreateEnumObject, &memory, DXFILELOAD_FROMMEMORY, &all);
	*next = S_FALSE;
	if (all) {
		*next = CALL(all, GetNextDataObject, &data);
		if (data)
			CALL(data, Release);
		CALL(all, Release);
	}
	return result;
}

static void mistakes(IDirectXFile *file)
{
	IDirectXFileEnumObject *all;
	IDirectXFileSaveObject *save;
	IDirectXFileData *data;
	DXFILELOADRESOURCE resource = {NULL, "none", "none"};
	static const char broken[] = "xof 0302txt 0032\nItem one { 0; 1.5; \"x\"; }\nItem two { 0; }\nNothing three { 0; 1.0; }\n";
	DXFILELOADMEMORY memory = {(void *)broken, sizeof broken - 1};
	HRESULT next;
	CHECK(DirectXFileCreate(NULL) == DXFILEERR_BADVALUE);
	CHECK(CALL(file, RegisterTemplates, "xof 0302txt 0032\ntemplate X {", 28) == DXFILEERR_PARSEERROR);
	CHECK(CALL(file, RegisterTemplates, "hello there you!", 16) == DXFILEERR_BADFILETYPE && CALL(file, RegisterTemplates, NULL, 0) == DXFILEERR_BADVALUE);
	CHECK(CALL(file, CreateEnumObject, "missing.x", DXFILELOAD_FROMFILE, &all) == DXFILEERR_FILENOTFOUND);
	CHECK(CALL(file, CreateEnumObject, NULL, DXFILELOAD_FROMFILE, &all) == DXFILEERR_BADVALUE);
	CHECK(CALL(file, CreateEnumObject, &resource, DXFILELOAD_FROMRESOURCE, &all) == DXFILEERR_RESOURCENOTFOUND);
	CHECK(opened(file, "xof 0303txt 0064\n", &next) == DXFILE_OK && next == DXFILEERR_NOMOREOBJECTS);
	CHECK(opened(file, "xof 0402txt 0032\n", &next) == DXFILEERR_BADFILEVERSION && opened(file, "xof 0302txt 0016\n", &next) == DXFILEERR_BADFILEFLOATSIZE);
	CHECK(opened(file, "xof 0302abc 0032\n", &next) == DXFILEERR_BADFILETYPE && opened(file, "xof 0302", &next) == DXFILEERR_BADFILETYPE);
	CHECK(opened(file, "xof 0302txt 0032\n}", &next) == DXFILE_OK && next == DXFILEERR_PARSEERROR);
	CHECK(CALL(file, CreateSaveObject, "no-folder\\a.x", DXFILEFORMAT_TEXT, &save) == DXFILEERR_BADFILE);
	CHECK(CALL(file, CreateSaveObject, NULL, DXFILEFORMAT_TEXT, &save) == DXFILEERR_BADVALUE);
	/* Values that are not there are nothing; what no template describes ends the file. */
	NEED(CALL(file, CreateEnumObject, &memory, DXFILELOAD_FROMMEMORY, &all) == DXFILE_OK);
	CHECK(CALL(all, GetNextDataObject, &data) == DXFILE_OK && has_text(data, "s", "x"));
	CALL(data, Release);
	CHECK(CALL(all, GetNextDataObject, &data) == DXFILE_OK && has(data, "f", &(float){0}, 4));
	CALL(data, Release);
	CHECK(CALL(all, GetNextDataObject, &data) == DXFILEERR_PARSEERROR && CALL(all, GetNextDataObject, &data) == DXFILEERR_NOMOREOBJECTS);
	CALL(all, Release);
}

#pragma pack(push, 1)
typedef struct {
	DWORD n;
	float f;
	WORD w[2];
	const char *s;
} item_values;

typedef struct {
	DWORD a, n;
	float f;
	const char *s;
	DWORD b;
} holder_values;
#pragma pack(pop)

static void writing(IDirectXFile *file, DXFILEFORMAT format, const char *head)
{
	static const char path[] = "d3dxof-client.x";
	item_values first = {2, 1.5f, {7, 8}, "hello"};
	holder_values second = {5, 0, 2.5f, "in", 6};
	const GUID *ids[] = {&item, &holder}, *none[] = {&given};
	IDirectXFileSaveObject *save = NULL;
	IDirectXFileEnumObject *all = NULL;
	IDirectXFileData *one = NULL, *two = NULL, *kid = NULL, *data;
	IDirectXFileDataReference *reference;
	IDirectXFileObject *below;
	char start[17] = "";
	DWORD done;
	NEED(CALL(file, CreateSaveObject, path, format, &save) == DXFILE_OK);
	CHECK(CALL(save, SaveTemplates, 2, ids) == DXFILE_OK && CALL(save, SaveTemplates, 1, none) == E_FAIL);
	NEED(CALL(save, CreateDataObject, &item, "one", NULL, sizeof first, &first, &one) == DXFILE_OK);
	NEED(CALL(save, CreateDataObject, &holder, "two", &given, sizeof second, &second, &two) == DXFILE_OK);
	NEED(CALL(save, CreateDataObject, &item, NULL, NULL, sizeof first, &first, &kid) == DXFILE_OK);
	CHECK(CALL(save, CreateDataObject, &given, NULL, NULL, 4, &first, &data) == DXFILEERR_BADVALUE);
	CHECK(CALL(two, AddDataObject, kid) == DXFILE_OK && CALL(two, AddDataReference, "one", NULL) == DXFILE_OK);
	CHECK(CALL(two, AddDataReference, NULL, NULL) == DXFILEERR_BADVALUE);
	CHECK(CALL(save, SaveData, one) == DXFILE_OK && CALL(save, SaveData, two) == DXFILE_OK);
	CALL(one, Release);
	CALL(two, Release);
	CALL(kid, Release);
	CHECK(!CALL(save, Release));
	const HANDLE written = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	CHECK(written != INVALID_HANDLE_VALUE && ReadFile(written, start, 16, &done, NULL) && !lstrcmpA(start, head));
	CloseHandle(written);
	NEED(CALL(file, CreateEnumObject, (void *)path, DXFILELOAD_FROMFILE, &all) == DXFILE_OK);
	NEED(CALL(all, GetNextDataObject, &one) == DXFILE_OK && CALL(all, GetNextDataObject, &two) == DXFILE_OK);
	look_at_first(one, FALSE);
	/* The library of Windows loses the value that follows a text in an inner structure; it is expected here. */
	CHECK(has(two, "a", &(DWORD){5}, 4) && has(two, "b", &(DWORD){6}, 4));
	NEED(CALL(two, GetNextObject, &below) == DXFILE_OK);
	if ((data = data_named(below, ""))) {
		look_at_first(data, FALSE);
		CALL(data, Release);
	}
	CALL(below, Release);
	NEED(CALL(two, GetNextObject, &below) == DXFILE_OK);
	if (CHECK(CALL(below, QueryInterface, &IID_IDirectXFileDataReference, (void **)&reference) == S_OK)) {
		CHECK(CALL(reference, Resolve, &data) == DXFILE_OK && has_text(data, "s", "hello"));
		CALL(data, Release);
		CALL(reference, Release);
	}
	CALL(below, Release);
	CHECK(CALL(all, GetNextDataObject, &data) == DXFILEERR_NOMOREOBJECTS);
	CALL(one, Release);
	CALL(two, Release);
	CALL(all, Release);
	CHECK(DeleteFileA(path));
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

ENTRY void raven_entry(void)
{
	char text[64];
	IDirectXFile *file = NULL, *made = NULL;
	CoInitialize(NULL);
	if (CHECK(CoCreateInstance(&CLSID_CDirectXFile, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectXFile, (void **)&made) == S_OK))
		CALL(made, Release);
	if (CHECK(DirectXFileCreate(&file) == DXFILE_OK)) {
		CHECK(CALL(file, RegisterTemplates, templates, sizeof templates - 1) == DXFILE_OK && CALL(file, RegisterTemplates, templates, sizeof templates - 1) == DXFILE_OK);
		reading(file);
		mistakes(file);
		writing(file, DXFILEFORMAT_TEXT, "xof 0303txt 0032");
		writing(file, DXFILEFORMAT_BINARY, "xof 0303bin 0032");
		writing(file, DXFILEFORMAT_COMPRESSED, "xof 0303bzip0032");
		CHECK(!CALL(file, Release));
	}
	wsprintfA(text, failures ? "FAIL: %d of %d\r\n" : "%d checks passed\r\n", failures ? failures : checks, checks);
	say(text);
	ExitProcess(failures != 0);
}
