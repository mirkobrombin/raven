/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the registry says of a kind of file, an address or a program: the class it belongs to, the command that
 * opens it, the names to show and its icon. */
#undef _WIN32_WINNT
#undef NTDDI_VERSION
#define _WIN32_WINNT 0x0a00
#define NTDDI_VERSION 0x0a000000
#include "items.h"
#include "association.h"

#define NO_ASSOCIATION HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION)

typedef struct {
	IQueryAssociations face;
	LONG references;
	/* The key of the extension or of the address itself, that of the class it names, and the one that stands behind every class. */
	HKEY kind, class, base;
	WCHAR progid[MAX_PATH];
} association;

static const WCHAR extensions[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\",
	addresses[] = L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\";

/* A text of a key, on the heap; NULL when there is none or it is empty. */
static WCHAR *text_of(HKEY key, const WCHAR *path, const WCHAR *name)
{
	DWORD size = 0;
	if (!key || RegGetValueW(key, path, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, NULL, &size))
		return NULL;
	WCHAR *const text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + sizeof(WCHAR));
	if (text && !RegGetValueW(key, path, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, text, &size) && *text)
		return text;
	HeapFree(GetProcessHeap(), 0, text);
	return NULL;
}

static void drop(WCHAR *text)
{
	if (text)
		HeapFree(GetProcessHeap(), 0, text);
}

static HKEY open_key(HKEY parent, const WCHAR *path)
{
	HKEY key = NULL;
	return !parent || RegOpenKeyExW(parent, path, 0, KEY_READ, &key) ? NULL : key;
}

static HKEY open_joined(HKEY parent, const WCHAR *first, const WCHAR *second)
{
	WCHAR path[2 * MAX_PATH];
	if (lstrlenW(first) + lstrlenW(second) >= (int)ARRAYSIZE(path))
		return NULL;
	lstrcpyW(path, first);
	lstrcatW(path, second);
	return open_key(parent, path);
}

/* The class a person chose for a kind of file or address, or the one its key names. */
static BOOL class_named(association *self, const WCHAR *settings, const WCHAR *name, BOOL ignore_choice)
{
	WCHAR *text = NULL;
	const HKEY chosen = ignore_choice ? NULL : open_joined(HKEY_CURRENT_USER, settings, name);
	if (chosen) {
		text = text_of(chosen, L"UserChoice", L"ProgId");
		RegCloseKey(chosen);
	}
	if (!text && settings == extensions)
		text = text_of(self->kind, NULL, NULL);
	if (!text)
		return FALSE;
	copy_text(self->progid, ARRAYSIZE(self->progid), text);
	drop(text);
	return (self->class = open_key(HKEY_CLASSES_ROOT, self->progid)) != NULL;
}

static void close_keys(association *self)
{
	if (self->class && self->class != self->kind)
		RegCloseKey(self->class);
	if (self->kind)
		RegCloseKey(self->kind);
	if (self->base)
		RegCloseKey(self->base);
	self->kind = self->class = self->base = NULL;
	self->progid[0] = 0;
}

static HRESULT WINAPI association_query(IQueryAssociations *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IQueryAssociations))
		return E_NOINTERFACE;
	*out = face;
	InterlockedIncrement(&((association *)face)->references);
	return S_OK;
}

static ULONG WINAPI association_reference(IQueryAssociations *face) { return InterlockedIncrement(&((association *)face)->references); }

static ULONG WINAPI association_release(IQueryAssociations *face)
{
	association *const self = (association *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		close_keys(self);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT WINAPI association_init(IQueryAssociations *face, ASSOCF flags, LPCWSTR name, HKEY key, HWND window)
{
	association *const self = (association *)face;
	close_keys(self);
	if (!name && !key)
		return E_INVALIDARG;
	if (!name) {
		self->kind = open_key(key, NULL);
		self->class = self->kind;
		return self->class ? S_OK : NO_ASSOCIATION;
	}
	if (flags & ASSOCF_INIT_DEFAULTTOSTAR)
		self->base = open_key(HKEY_CLASSES_ROOT, L"*");
	else if (flags & ASSOCF_INIT_DEFAULTTOFOLDER)
		self->base = open_key(HKEY_CLASSES_ROOT, L"Folder");
	if (flags & ASSOCF_OPEN_BYEXENAME) {
		self->kind = open_joined(HKEY_CLASSES_ROOT, L"Applications\\", file_part(name));
		self->class = self->kind;
		return self->class || self->base ? S_OK : NO_ASSOCIATION;
	}
	if (*name == L'{') {
		self->kind = open_joined(HKEY_CLASSES_ROOT, L"CLSID\\", name);
		WCHAR *const progid = (flags & ASSOCF_INIT_NOREMAPCLSID) ? NULL : text_of(self->kind, L"ProgID", NULL);
		if (progid) {
			copy_text(self->progid, ARRAYSIZE(self->progid), progid);
			self->class = open_key(HKEY_CLASSES_ROOT, progid);
			drop(progid);
		}
	} else {
		const WCHAR *extension = NULL;
		if (*name == L'.')
			extension = name;
		else if (is_absolute(name))
			for (const WCHAR *at = file_part(name); *at; ++at)
				if (*at == L'.')
					extension = at;
		if (is_absolute(name) && !extension)
			return self->base ? S_OK : NO_ASSOCIATION;
		self->kind = open_key(HKEY_CLASSES_ROOT, extension ? extension : name);
		if (extension)
			class_named(self, extensions, extension, flags & ASSOCF_NOUSERSETTINGS);
		else if (!class_named(self, addresses, name, flags & ASSOCF_NOUSERSETTINGS))
			copy_text(self->progid, ARRAYSIZE(self->progid), name);
	}
	if (!self->class)
		self->class = self->kind;
	return self->class || self->base ? S_OK : NO_ASSOCIATION;
}

/* The verb asked for, or else the one the class prefers, "open", or the first it has. */
static HKEY verb_key(HKEY class, const WCHAR *verb)
{
	WCHAR name[128];
	const HKEY shell = open_key(class, L"shell");
	HKEY key = NULL;
	if (!shell)
		return NULL;
	if (verb && *verb) {
		key = open_key(shell, verb);
	} else {
		WCHAR *const preferred = text_of(shell, NULL, NULL);
		if (preferred) {
			for (WCHAR *at = preferred; *at; ++at)
				if (*at == L',' || *at == L' ')
					*at = 0;
			key = open_key(shell, preferred);
			drop(preferred);
		}
		DWORD size = ARRAYSIZE(name);
		if (!key && !(key = open_key(shell, L"open")) && !RegEnumKeyExW(shell, 0, name, &size, NULL, NULL, NULL, NULL))
			key = open_key(shell, name);
	}
	RegCloseKey(shell);
	return key;
}

/* A text under a verb of the class, or of what stands behind it. */
static WCHAR *verb_text(const association *self, const WCHAR *verb, const WCHAR *path, const WCHAR *name)
{
	const HKEY classes[] = {self->class, self->base};
	WCHAR *text = NULL;
	for (UINT index = 0; index < ARRAYSIZE(classes) && !text; ++index) {
		const HKEY key = verb_key(classes[index], verb);
		if (key) {
			text = text_of(key, path, name);
			RegCloseKey(key);
		}
	}
	return text;
}

static WCHAR *class_text(const association *self, const WCHAR *path, const WCHAR *name)
{
	WCHAR *text = text_of(self->class, path, name);
	if (!text && self->kind != self->class)
		text = text_of(self->kind, path, name);
	return text ? text : text_of(self->base, path, name);
}

static WCHAR *copy_of(const WCHAR *text)
{
	WCHAR *const copy = HeapAlloc(GetProcessHeap(), 0, (lstrlenW(text) + 1) * sizeof(WCHAR));
	return copy ? lstrcpyW(copy, text) : NULL;
}

/* The program of a command line, with its whole path when it is found. */
static WCHAR *program_of(WCHAR *command)
{
	WCHAR path[MAX_PATH];
	WCHAR *at = command, *start = command;
	if (!command)
		return NULL;
	if (*command == L'"') {
		start = ++at;
		while (*at && *at != L'"')
			++at;
	} else {
		/* A path with blanks and no quotes ends at the first part that names a file. */
		for (;;) {
			while (*at && *at != L' ')
				++at;
			const WCHAR blank = *at;
			*at = 0;
			if (!blank || GetFileAttributesW(start) != INVALID_FILE_ATTRIBUTES || SearchPathW(NULL, start, L".exe", MAX_PATH, path, NULL))
				break;
			*at++ = blank;
		}
	}
	*at = 0;
	WCHAR *const program = copy_of(SearchPathW(NULL, start, L".exe", MAX_PATH, path, NULL) ? path : start);
	drop(command);
	return program;
}

/* A text that names a string of a library, "@file,-number", as that string. */
static WCHAR *shown(WCHAR *text)
{
	WCHAR string[512];
	if (!text || *text != L'@' || FAILED(SHLoadIndirectString(text, string, ARRAYSIZE(string), NULL)))
		return text;
	drop(text);
	return copy_of(string);
}

/* What a program calls itself: under Applications, in its version, or else the name of its file. */
static WCHAR *program_name(WCHAR *program)
{
	WCHAR *name = NULL;
	DWORD unused, size;
	if (!program)
		return NULL;
	const HKEY key = open_joined(HKEY_CLASSES_ROOT, L"Applications\\", file_part(program));
	if (key) {
		name = shown(text_of(key, NULL, L"FriendlyAppName"));
		RegCloseKey(key);
	}
	if (!name) {
		const HMODULE library = LoadLibraryW(L"version.dll");
		DWORD (WINAPI *const size_of)(LPCWSTR, DWORD *) = library ? (void *)GetProcAddress(library, "GetFileVersionInfoSizeW") : NULL;
		BOOL (WINAPI *const read)(LPCWSTR, DWORD, DWORD, void *) = library ? (void *)GetProcAddress(library, "GetFileVersionInfoW") : NULL;
		BOOL (WINAPI *const query)(const void *, LPCWSTR, void **, UINT *) = library ? (void *)GetProcAddress(library, "VerQueryValueW") : NULL;
		void *const block = size_of && read && query && (size = size_of(program, &unused)) ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
		const WORD *languages;
		const WCHAR *found;
		UINT length;
		if (block && read(program, 0, size, block) && query(block, L"\\VarFileInfo\\Translation", (void **)&languages, &length) && length >= 4) {
			WCHAR path[64];
			wsprintfW(path, L"\\StringFileInfo\\%04x%04x\\FileDescription", languages[0], languages[1]);
			if (query(block, path, (void **)&found, &length) && length && *found)
				name = copy_of(found);
		}
		if (block)
			HeapFree(GetProcessHeap(), 0, block);
		if (library)
			FreeLibrary(library);
	}
	if (!name)
		name = copy_of(file_part(program));
	drop(program);
	return name;
}

void raven_program_name(const WCHAR *program, WCHAR *out, int room)
{
	WCHAR *const name = program_name(copy_of(program));
	lstrcpynW(out, name ? name : L"", room);
	drop(name);
}

static WCHAR *document_name(const association *self)
{
	WCHAR *const name = shown(class_text(self, NULL, L"FriendlyTypeName"));
	return name ? name : class_text(self, NULL, NULL);
}

static WCHAR *string_of(const association *self, ASSOCSTR which, const WCHAR *extra)
{
	switch (which) {
	case ASSOCSTR_COMMAND: return verb_text(self, extra, L"command", NULL);
	case ASSOCSTR_EXECUTABLE: return program_of(verb_text(self, extra, L"command", NULL));
	case ASSOCSTR_FRIENDLYDOCNAME: return document_name(self);
	case ASSOCSTR_FRIENDLYAPPNAME: return program_name(program_of(verb_text(self, extra, L"command", NULL)));
	case ASSOCSTR_NOOPEN: return class_text(self, NULL, L"NoOpen");
	case ASSOCSTR_SHELLNEWVALUE: return text_of(self->kind, L"ShellNew", extra);
	case ASSOCSTR_DDECOMMAND: return verb_text(self, extra, L"ddeexec", NULL);
	case ASSOCSTR_DDEIFEXEC: return verb_text(self, extra, L"ddeexec\\ifexec", NULL);
	case ASSOCSTR_DDEAPPLICATION: return verb_text(self, extra, L"ddeexec\\application", NULL);
	case ASSOCSTR_DDETOPIC: return verb_text(self, extra, L"ddeexec\\topic", NULL);
	case ASSOCSTR_INFOTIP: return shown(class_text(self, NULL, L"InfoTip"));
	case ASSOCSTR_QUICKTIP: return shown(class_text(self, NULL, L"QuickTip"));
	case ASSOCSTR_TILEINFO: return shown(class_text(self, NULL, L"TileInfo"));
	case ASSOCSTR_CONTENTTYPE: return text_of(self->kind, NULL, L"Content Type");
	case ASSOCSTR_DEFAULTICON: return class_text(self, L"DefaultIcon", NULL);
	case ASSOCSTR_SHELLEXTENSION: {
		WCHAR path[128] = L"shellex\\";
		if (!extra || lstrlenW(extra) > 100)
			return NULL;
		lstrcatW(path, extra);
		return class_text(self, path, NULL);
	}
	case ASSOCSTR_DROPTARGET: return verb_text(self, extra, L"DropTarget", L"CLSID");
	case ASSOCSTR_DELEGATEEXECUTE: return verb_text(self, extra, L"command", L"DelegateExecute");
	case ASSOCSTR_PROGID: return self->progid[0] ? copy_of(self->progid) : NULL;
	case ASSOCSTR_APPID: return class_text(self, L"Application", L"AppUserModelID");
	case ASSOCSTR_APPPUBLISHER: return shown(class_text(self, L"Application", L"ApplicationCompany"));
	case ASSOCSTR_APPICONREFERENCE: return class_text(self, L"Application", L"ApplicationIcon");
	default: return NULL;
	}
}

static HRESULT WINAPI association_string(IQueryAssociations *face, ASSOCF flags, ASSOCSTR which, LPCWSTR extra, LPWSTR out, DWORD *room)
{
	if (!room || which <= 0 || which >= ASSOCSTR_MAX)
		return E_INVALIDARG;
	WCHAR *const text = string_of((association *)face, which, extra);
	HRESULT status = S_OK;
	if (!text)
		return NO_ASSOCIATION;
	const DWORD needed = lstrlenW(text) + 1;
	if (!out) {
		*room = needed;
		status = S_FALSE;
	} else if (*room >= needed) {
		lstrcpyW(out, text);
		*room = needed;
	} else {
		if (*room)
			lstrcpynW(out, text, flags & ASSOCF_NOTRUNCATE ? 1 : *room);
		*room = needed;
		status = E_POINTER;
	}
	drop(text);
	return status;
}

static HRESULT WINAPI association_key(IQueryAssociations *face, ASSOCF flags, ASSOCKEY which, LPCWSTR extra, HKEY *out)
{
	association *const self = (association *)face;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (which == ASSOCKEY_SHELLEXECCLASS || which == ASSOCKEY_CLASS)
		*out = open_key(self->class ? self->class : self->base, NULL);
	else if (which == ASSOCKEY_BASECLASS)
		*out = open_key(self->base, NULL);
	else if (which == ASSOCKEY_APP) {
		WCHAR *const program = string_of(self, ASSOCSTR_EXECUTABLE, extra);
		if (program)
			*out = open_joined(HKEY_CLASSES_ROOT, L"Applications\\", file_part(program));
		drop(program);
	} else
		return E_INVALIDARG;
	return *out ? S_OK : NO_ASSOCIATION;
}

static HRESULT WINAPI association_data(IQueryAssociations *face, ASSOCF flags, ASSOCDATA which, LPCWSTR extra, LPVOID out, DWORD *room)
{
	association *const self = (association *)face;
	const WCHAR *path = NULL, *name = NULL;
	HKEY verb = NULL, key = self->class;
	switch (which) {
	case ASSOCDATA_EDITFLAGS: name = L"EditFlags"; break;
	case ASSOCDATA_VALUE: name = extra; break;
	case ASSOCDATA_NOACTIVATEHANDLER: path = L"ddeexec"; name = L"NoActivateHandler"; key = verb = verb_key(self->class, extra); break;
	case ASSOCDATA_MSIDESCRIPTOR: path = name = L"command"; key = verb = verb_key(self->class, extra); break;
	case ASSOCDATA_HASPERUSERASSOC: return S_FALSE;
	default: return E_INVALIDARG;
	}
	const LONG status = key ? RegGetValueW(key, path, name, RRF_RT_ANY, NULL, out, room) : ERROR_FILE_NOT_FOUND;
	if (verb)
		RegCloseKey(verb);
	return status == ERROR_MORE_DATA ? E_POINTER : status ? NO_ASSOCIATION : out || !room ? S_OK : S_FALSE;
}

static HRESULT WINAPI association_enum(IQueryAssociations *face, ASSOCF flags, ASSOCENUM which, LPCWSTR extra, REFIID iid, LPVOID *out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static const IQueryAssociationsVtbl association_table = {association_query, association_reference, association_release, association_init,
	association_string, association_key, association_data, association_enum};

HRESULT raven_association(REFIID iid, void **out)
{
	association *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IQueryAssociationsVtbl *)&association_table;
	self->references = 1;
	const HRESULT status = association_query(&self->face, iid, out);
	association_release(&self->face);
	return status;
}

HRESULT WINAPI AssocCreate(CLSID class, REFIID iid, LPVOID *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return IsEqualGUID(&class, &CLSID_QueryAssociations) || IsEqualGUID(&class, &IID_IQueryAssociations) ? raven_association(iid, out) :
		CLASS_E_CLASSNOTAVAILABLE;
}

/* The first class that names something: a key, a class by its name, or what stands behind files and folders. */
HRESULT WINAPI AssocCreateForClasses(const ASSOCIATIONELEMENT *classes, ULONG count, REFIID iid, void **out)
{
	IQueryAssociations *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!classes || !count)
		return E_INVALIDARG;
	HRESULT status = raven_association(&IID_IQueryAssociations, (void **)&made);
	if (FAILED(status))
		return status;
	status = NO_ASSOCIATION;
	for (ULONG index = 0; index < count && FAILED(status); ++index)
		switch (classes[index].ac) {
		case ASSOCCLASS_SHELL_KEY: case ASSOCCLASS_PROGID_KEY: case ASSOCCLASS_CLSID_KEY: case ASSOCCLASS_APP_KEY:
			status = association_init(made, 0, NULL, classes[index].hkClass, NULL);
			break;
		case ASSOCCLASS_APP_STR: status = association_init(made, ASSOCF_OPEN_BYEXENAME, classes[index].pszClass, NULL, NULL); break;
		case ASSOCCLASS_FOLDER: status = association_init(made, 0, L"Folder", NULL, NULL); break;
		case ASSOCCLASS_STAR: status = association_init(made, 0, L"*", NULL, NULL); break;
		default: status = association_init(made, 0, classes[index].pszClass, NULL, NULL); break;
		}
	if (SUCCEEDED(status))
		status = made->lpVtbl->QueryInterface(made, iid, out);
	made->lpVtbl->Release(made);
	return status;
}

static HRESULT query_string(ASSOCF flags, ASSOCSTR which, const WCHAR *name, HKEY key, const WCHAR *extra, WCHAR *out, DWORD *room)
{
	IQueryAssociations *made;
	HRESULT status = raven_association(&IID_IQueryAssociations, (void **)&made);
	if (FAILED(status))
		return status;
	status = association_init(made, flags, name, key, NULL);
	if (SUCCEEDED(status))
		status = association_string(made, flags, which, extra, out, room);
	made->lpVtbl->Release(made);
	return status;
}

/* The narrow forms: the text comes back whole and goes to the caller as far as it fits. */
static HRESULT query_narrow(ASSOCF flags, ASSOCSTR which, const char *name, HKEY key, const char *extra, char *out, DWORD *room)
{
	WCHAR wide_name[MAX_PATH], wide_extra[MAX_PATH];
	DWORD length = 0;
	if (!room)
		return E_INVALIDARG;
	if ((name && !MultiByteToWideChar(CP_ACP, 0, name, -1, wide_name, MAX_PATH)) || (extra && !MultiByteToWideChar(CP_ACP, 0, extra, -1, wide_extra, MAX_PATH)))
		return E_INVALIDARG;
	const WCHAR *const more = extra ? wide_extra : NULL;
	HRESULT status = query_string(flags, which, name ? wide_name : NULL, key, more, NULL, &length);
	if (FAILED(status))
		return status;
	WCHAR *const text = HeapAlloc(GetProcessHeap(), 0, length * sizeof(WCHAR));
	if (!text)
		return E_OUTOFMEMORY;
	status = query_string(flags, which, name ? wide_name : NULL, key, more, text, &length);
	if (SUCCEEDED(status)) {
		const DWORD needed = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
		if (!out)
			status = S_FALSE;
		else if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, *room, NULL, NULL)) {
			if (*room)
				out[flags & ASSOCF_NOTRUNCATE ? 0 : *room - 1] = 0;
			status = E_POINTER;
		}
		*room = needed;
	}
	drop(text);
	return status;
}

HRESULT WINAPI AssocQueryStringW(ASSOCF flags, ASSOCSTR which, LPCWSTR name, LPCWSTR extra, LPWSTR out, DWORD *room)
{
	return query_string(flags, which, name, NULL, extra, out, room);
}

HRESULT WINAPI AssocQueryStringA(ASSOCF flags, ASSOCSTR which, LPCSTR name, LPCSTR extra, LPSTR out, DWORD *room)
{
	return query_narrow(flags, which, name, NULL, extra, out, room);
}

HRESULT WINAPI AssocQueryStringByKeyW(ASSOCF flags, ASSOCSTR which, HKEY key, LPCWSTR extra, LPWSTR out, DWORD *room)
{
	return query_string(flags, which, NULL, key, extra, out, room);
}

HRESULT WINAPI AssocQueryStringByKeyA(ASSOCF flags, ASSOCSTR which, HKEY key, LPCSTR extra, LPSTR out, DWORD *room)
{
	return query_narrow(flags, which, NULL, key, extra, out, room);
}

HRESULT WINAPI AssocQueryKeyW(ASSOCF flags, ASSOCKEY which, LPCWSTR name, LPCWSTR extra, HKEY *out)
{
	IQueryAssociations *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	HRESULT status = raven_association(&IID_IQueryAssociations, (void **)&made);
	if (FAILED(status))
		return status;
	status = association_init(made, flags, name, NULL, NULL);
	if (SUCCEEDED(status))
		status = association_key(made, flags, which, extra, out);
	made->lpVtbl->Release(made);
	return status;
}

HRESULT WINAPI AssocQueryKeyA(ASSOCF flags, ASSOCKEY which, LPCSTR name, LPCSTR extra, HKEY *out)
{
	WCHAR wide_name[MAX_PATH], wide_extra[MAX_PATH];
	if ((name && !MultiByteToWideChar(CP_ACP, 0, name, -1, wide_name, MAX_PATH)) || (extra && !MultiByteToWideChar(CP_ACP, 0, extra, -1, wide_extra, MAX_PATH)))
		return E_INVALIDARG;
	return AssocQueryKeyW(flags, which, name ? wide_name : NULL, extra ? wide_extra : NULL, out);
}

/* Kinds of file --------------------------------------------------------------------------------------------- */

static const struct {
	PERCEIVED type;
	const WCHAR *name;
	/* The extensions, each between two dots. */
	const WCHAR *extensions;
} perceived[] = {
	{PERCEIVED_TYPE_TEXT, L"text", L".asm.asmx.asp.aspx.c.cc.cpp.css.cxx.def.diz.h.hpp.hta.htm.html.htt.hxx.inc.ini.js.log.php.py.rtf.sql.txt.xhtml.xml.xsl."},
	{PERCEIVED_TYPE_IMAGE, L"image", L".bmp.dib.emf.gif.ico.jfif.jpe.jpeg.jpg.png.svg.tif.tiff.webp.wmf."},
	{PERCEIVED_TYPE_AUDIO, L"audio", L".aac.aif.aifc.aiff.au.flac.m3u.m4a.mid.midi.mp2.mp3.ogg.opus.rmi.snd.wav.wma.wpl."},
	{PERCEIVED_TYPE_VIDEO, L"video", L".3gp.asf.asx.avi.flv.m1v.m2ts.m4v.mkv.mov.mp4.mpe.mpeg.mpg.mts.ts.webm.wmv.wvx."},
	{PERCEIVED_TYPE_COMPRESSED, L"compressed", L".cab.gz.rar.tar.tgz.zip.7z."},
	{PERCEIVED_TYPE_DOCUMENT, L"document", L".doc.docm.docx.dot.dotx.mht.mhtml.pdf.pot.ppt.pptx.xls.xlsm.xlsx.xps."},
	{PERCEIVED_TYPE_SYSTEM, L"system", L".cpl.cur.dll.drv.fon.fot.ocx.sys.ttc.ttf.vxd."},
	{PERCEIVED_TYPE_APPLICATION, L"application", L".bat.cmd.com.exe.msc.msi.pif.scr."},
	{PERCEIVED_TYPE_CONTACTS, L"contact", L".contact.group.vcf."},
};

/* Whether a list holds an extension between two of its dots. */
static BOOL listed(const WCHAR *list, const WCHAR *extension)
{
	const int length = lstrlenW(extension);
	if (length < 2)
		return FALSE;
	for (; *list; ++list)
		if (*list == L'.' && list[length] == L'.' && CompareStringOrdinal(list, length, extension, length, TRUE) == CSTR_EQUAL)
			return TRUE;
	return FALSE;
}

static const WCHAR *extension_of(const WCHAR *name)
{
	const WCHAR *extension = NULL;
	for (const WCHAR *at = file_part(name); *at; ++at)
		if (*at == L'.')
			extension = at;
	return extension;
}

HRESULT WINAPI AssocGetPerceivedType(LPCWSTR extension, PERCEIVED *type, PERCEIVEDFLAG *source, LPWSTR *text)
{
	const WCHAR *name = NULL;
	WCHAR *own = NULL;
	if (!extension || !type)
		return E_INVALIDARG;
	*type = PERCEIVED_TYPE_UNSPECIFIED;
	if (source)
		*source = PERCEIVEDFLAG_UNDEFINED;
	if (text)
		*text = NULL;
	const HKEY key = open_key(HKEY_CLASSES_ROOT, extension);
	if (key) {
		own = text_of(key, NULL, L"PerceivedType");
		RegCloseKey(key);
	}
	if (own) {
		*type = PERCEIVED_TYPE_CUSTOM;
		name = own;
		for (UINT index = 0; index < ARRAYSIZE(perceived); ++index)
			if (!lstrcmpiW(own, perceived[index].name))
				*type = perceived[index].type;
		if (source)
			*source = PERCEIVEDFLAG_SOFTCODED;
	} else {
		for (UINT index = 0; index < ARRAYSIZE(perceived) && !name; ++index)
			if (listed(perceived[index].extensions, extension)) {
				*type = perceived[index].type;
				name = perceived[index].name;
			}
		if (source && name)
			*source = PERCEIVEDFLAG_HARDCODED;
	}
	HRESULT status = name ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	if (name && text) {
		const SIZE_T size = (lstrlenW(name) + 1) * sizeof(WCHAR);
		if ((*text = CoTaskMemAlloc(size)))
			CopyMemory(*text, name, size);
		else
			status = E_OUTOFMEMORY;
	}
	drop(own);
	return status;
}

/* The files that run something when they are opened. */
BOOL WINAPI AssocIsDangerous(LPCWSTR name)
{
	static const WCHAR dangerous[] = L".ade.adp.app.asp.bas.bat.cer.chm.cmd.com.cpl.crt.csh.exe.fxp.gadget.hlp.hta.inf.ins.isp.its.js.jse.ksh.lnk.mad.maf"
		".mag.mam.maq.mar.mas.mat.mau.mav.maw.mda.mdb.mde.mdt.mdw.mdz.msc.msi.msp.mst.ops.pcd.pif.prf.prg.ps1.pst.reg.scf.scr.sct.shb.shs.tmp.url"
		".vb.vbe.vbp.vbs.vsmacros.vss.vst.vsw.ws.wsc.wsf.wsh.";
	const WCHAR *const extension = name ? extension_of(name) : NULL;
	return extension && listed(dangerous, extension);
}
