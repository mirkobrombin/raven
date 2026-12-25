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
