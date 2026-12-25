/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: data sources from connection strings (IDataInitialize), "Provider=MSDASQL;Data Source=stock;User ID=me", from files
 * that hold one, and from what the user picks (IDBPromptInitialize). The names in a string are those the provider gives its properties. */
#include "data.h"
#include <commdlg.h>

typedef struct {
	IDataInitialize face;
	IDBPromptInitialize prompt;
	LONG references;
} initializer;

typedef struct {
	WCHAR *name, *value;
} pair;

typedef struct {
	pair *pairs;
	int count;
} assignments;

/* Names in connection strings that differ from the description of the property, or that a provider without descriptions has, too. */
static const struct {
	const WCHAR *name;
	DBPROPID id;
} known_names[] = {
	{L"Data Source", DBPROP_INIT_DATASOURCE}, {L"Location", DBPROP_INIT_LOCATION}, {L"User ID", DBPROP_AUTH_USERID}, {L"UID", DBPROP_AUTH_USERID},
	{L"Password", DBPROP_AUTH_PASSWORD}, {L"PWD", DBPROP_AUTH_PASSWORD}, {L"Initial Catalog", DBPROP_INIT_CATALOG},
	{L"Extended Properties", DBPROP_INIT_PROVIDERSTRING}, {L"Mode", DBPROP_INIT_MODE}, {L"Prompt", DBPROP_INIT_PROMPT},
	{L"Connect Timeout", DBPROP_INIT_TIMEOUT}, {L"Locale Identifier", DBPROP_INIT_LCID}, {L"Integrated Security", DBPROP_AUTH_INTEGRATED},
	{L"Persist Security Info", DBPROP_AUTH_PERSIST_SENSITIVE_AUTHINFO}, {L"General Timeout", DBPROP_INIT_GENERALTIMEOUT},
	{L"Asynchronous Processing", DBPROP_INIT_ASYNCH}, {L"Window Handle", DBPROP_INIT_HWND}, {L"Protection Level", DBPROP_INIT_PROTECTION_LEVEL},
	{L"Impersonation Level", DBPROP_INIT_IMPERSONATION_LEVEL}, {L"Mask Password", DBPROP_AUTH_MASK_PASSWORD},
	{L"Encrypt Password", DBPROP_AUTH_ENCRYPT_PASSWORD}, {L"Cache Authentication", DBPROP_AUTH_CACHE_AUTHINFO},
	{L"Persist Encrypted", DBPROP_AUTH_PERSIST_ENCRYPTED}, {L"OLE DB Services", DBPROP_INIT_OLEDBSERVICES},
};

/* What Mode may be, besides a number. */
static const struct {
	const WCHAR *name;
	LONG value;
} modes[] = {
	{L"Read", DB_MODE_READ}, {L"Write", DB_MODE_WRITE}, {L"ReadWrite", DB_MODE_READWRITE}, {L"Share Deny Read", DB_MODE_SHARE_DENY_READ},
	{L"Share Deny Write", DB_MODE_SHARE_DENY_WRITE}, {L"Share Exclusive", DB_MODE_SHARE_EXCLUSIVE}, {L"Share Deny None", DB_MODE_SHARE_DENY_NONE},
};

static void free_assignments(assignments *list)
{
	int index;
	for (index = 0; index < list->count; ++index) {
		release_memory(list->pairs[index].name);
		release_memory(list->pairs[index].value);
	}
	release_memory(list->pairs);
	ZeroMemory(list, sizeof *list);
}

static BOOL blank(WCHAR letter) { return letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n'; }

/* A copy without the blanks around. */
static WCHAR *trimmed(const WCHAR *from, int length)
{
	WCHAR *made;
	while (length && blank(*from))
		++from, --length;
	while (length && blank(from[length - 1]))
		--length;
	if ((made = allocate((length + 1) * sizeof(WCHAR))))
		CopyMemory(made, from, length * sizeof(WCHAR));
	return made;
}

/* A value in quotes of either kind holds anything, the quote itself doubled. */
static WCHAR *quoted(const WCHAR **from)
{
	const WCHAR quote = *(*from)++;
	WCHAR *const made = allocate((lstrlenW(*from) + 1) * sizeof(WCHAR)), *out = made;
	while (made && **from) {
		if (**from == quote && *++*from != quote)
			return made;
		*out++ = *(*from)++;
	}
	release_memory(made);
	return NULL;
}

/* NAME=VALUE;... where "==" in a name is an equals sign. A name that comes twice counts the last time. */
static HRESULT parse(const WCHAR *text, assignments *out)
{
	ZeroMemory(out, sizeof *out);
	while (text && *text) {
		const WCHAR *start;
		WCHAR name[256];
		pair *grown, made;
		int length = 0, index;
		while (blank(*text) || *text == ';')
			++text;
		if (!*text)
			break;
		for (; *text && (*text != '=' || text[1] == '='); ++text) {
			text += *text == '=';
			if (length < (int)ARRAYSIZE(name) - 1)
				name[length++] = *text;
		}
		if (!*text) {
			free_assignments(out);
			return DB_E_BADINITSTRING;
		}
		for (++text; blank(*text);)
			++text;
		made.name = trimmed(name, length);
		if (*text == '"' || *text == '\'') {
			made.value = quoted(&text);
			while (blank(*text))
				++text;
		} else {
			for (start = text; *text && *text != ';';)
				++text;
			made.value = trimmed(start, (int)(text - start));
		}
		if (!made.name || !made.value || (*text && *text != ';')) {
			release_memory(made.name);
			release_memory(made.value);
			free_assignments(out);
			return DB_E_BADINITSTRING;
		}
		for (index = 0; index < out->count; ++index)
			if (!lstrcmpiW(out->pairs[index].name, made.name))
				break;
		if (index < out->count) {
			release_memory(out->pairs[index].name);
			release_memory(out->pairs[index].value);
			out->pairs[index] = made;
			continue;
		}
		if (!(grown = allocate((out->count + 1) * sizeof *grown))) {
			release_memory(made.name);
			release_memory(made.value);
			free_assignments(out);
			return E_OUTOFMEMORY;
		}
		CopyMemory(grown, out->pairs, out->count * sizeof *grown);
		grown[out->count++] = made;
		release_memory(out->pairs);
		out->pairs = grown;
	}
	return S_OK;
}

static const WCHAR *find_value(const assignments *list, const WCHAR *name)
{
	int index;
	for (index = 0; index < list->count; ++index)
		if (!lstrcmpiW(list->pairs[index].name, name))
			return list->pairs[index].value;
	return NULL;
}

static HRESULT find_provider(const WCHAR *name, CLSID *out)
{
	WCHAR plain[128];
	int length = 0;
	if (!name || !*name) {
		*out = CLSID_MSDASQL;
		return S_OK;
	}
	if (*name == '{')
		return FAILED(CLSIDFromString(name, out)) ? REGDB_E_CLASSNOTREG : S_OK;
	if (SUCCEEDED(CLSIDFromProgID(name, out)))
		return S_OK;
	/* A version may follow the name of what is there without one. */
	lstrcpynW(plain, name, ARRAYSIZE(plain));
	length = lstrlenW(plain);
	while (length && plain[length - 1] != '.')
		--length;
	if (length) {
		plain[length - 1] = 0;
		if (SUCCEEDED(CLSIDFromProgID(plain, out)))
			return S_OK;
	}
	return REGDB_E_CLASSNOTREG;
}

/* properties */

static void free_infos(DBPROPINFOSET *sets, ULONG count, WCHAR *texts)
{
	ULONG set, index;
	for (set = 0; set < count; ++set) {
		for (index = 0; index < sets[set].cPropertyInfos; ++index)
			VariantClear(&sets[set].rgPropertyInfos[index].vValues);
		CoTaskMemFree(sets[set].rgPropertyInfos);
	}
	CoTaskMemFree(sets);
	CoTaskMemFree(texts);
}

/* The value a text stands for in a property of that type. */
static HRESULT make_value(DBPROPID id, const WCHAR *text, VARTYPE type, VARIANT *out)
{
	VARIANT given;
	HRESULT status;
	int index;
	VariantInit(out);
	V_VT(&given) = VT_BSTR;
	if (id == DBPROP_INIT_MODE) {
		LONG value = 0;
		/* Several may be joined: "Read|Share Deny None". */
		while (*text) {
			const WCHAR *end = text;
			WCHAR one[32];
			while (*end && *end != '|')
				++end;
			lstrcpynW(one, text, min((int)(end - text) + 1, (int)ARRAYSIZE(one)));
			for (index = 0; index < (int)ARRAYSIZE(modes) && lstrcmpiW(modes[index].name, one); ++index)
				;
			if (index == ARRAYSIZE(modes))
				break;
			value |= modes[index].value;
			text = *end ? end + 1 : end;
		}
		if (!*text) {
			V_VT(out) = VT_I4;
			V_I4(out) = value;
			return S_OK;
		}
	}
	if (type == VT_BOOL && (!lstrcmpiW(text, L"yes") || !lstrcmpiW(text, L"no"))) {
		V_VT(out) = VT_BOOL;
		V_BOOL(out) = !lstrcmpiW(text, L"yes") ? VARIANT_TRUE : VARIANT_FALSE;
		return S_OK;
	}
	if (!(V_BSTR(&given) = SysAllocString(text)))
		return E_OUTOFMEMORY;
	if (type == VT_BSTR || type == VT_EMPTY) {
		*out = given;
		return S_OK;
	}
	status = VariantChangeTypeEx(out, &given, LOCALE_USER_DEFAULT, VARIANT_NOUSEROVERRIDE, type);
	SysFreeString(V_BSTR(&given));
	return FAILED(status) ? DB_E_BADINITSTRING : S_OK;
}

/* Adds `name=value;` to a text of the provider's own, for what OLE DB has no property for. */
static HRESULT add_extended(BSTR *extended, const pair *from)
{
	const int before = *extended ? (int)SysStringLen(*extended) : 0;
	const BOOL joined = before && (*extended)[before - 1] != ';';
	BSTR made = SysAllocStringLen(NULL, before + joined + lstrlenW(from->name) + lstrlenW(from->value) + 2);
	if (!made)
		return E_OUTOFMEMORY;
	lstrcpyW(made, before ? *extended : L"");
	if (joined)
		lstrcatW(made, L";");
	lstrcatW(made, from->name);
	lstrcatW(made, L"=");
	lstrcatW(made, from->value);
	lstrcatW(made, L";");
	SysFreeString(*extended);
	*extended = made;
	return S_OK;
}

static HRESULT set_property(IDBProperties *properties, const GUID *set, DBPROPID id, VARIANT *value)
{
	DBPROP property = {.dwPropertyID = id, .dwOptions = DBPROPOPTIONS_OPTIONAL};
	DBPROPSET whole = {&property, 1, *set};
	property.vValue = *value;
	return IDBProperties_SetProperties(properties, 1, &whole);
}

static HRESULT apply(IUnknown *source, const assignments *list)
{
	const DBPROPIDSET wanted = {NULL, 0, DBPROPSET_DBINITALL};
	IDBProperties *properties;
	DBPROPINFOSET *sets = NULL;
	WCHAR *texts = NULL;
	BSTR extended = NULL;
	ULONG count = 0, set, index;
	HRESULT status = IUnknown_QueryInterface(source, &IID_IDBProperties, (void **)&properties);
	int each;
	if (FAILED(status))
		return status;
	if (FAILED(IDBProperties_GetPropertyInfo(properties, 1, &wanted, &count, &sets, &texts)))
		count = 0;
	for (each = 0; each < list->count && SUCCEEDED(status); ++each) {
		const pair *const from = list->pairs + each;
		const GUID *group = NULL;
		DBPROPID id = 0;
		VARTYPE type = VT_EMPTY;
		VARIANT value;
		int known;
		if (!lstrcmpiW(from->name, L"Provider"))
			continue;
		for (set = 0; set < count && !group; ++set)
			for (index = 0; index < sets[set].cPropertyInfos && !group; ++index) {
				const DBPROPINFO *const info = sets[set].rgPropertyInfos + index;
				if (info->pwszDescription && !lstrcmpiW(info->pwszDescription, from->name)) {
					group = &sets[set].guidPropertySet;
					id = info->dwPropertyID;
					type = info->vtType;
				}
			}
		for (known = 0; known < (int)ARRAYSIZE(known_names) && !group; ++known)
			if (!lstrcmpiW(known_names[known].name, from->name)) {
				group = &DBPROPSET_DBINIT;
				id = known_names[known].id;
				for (set = 0; set < count; ++set)
					for (index = 0; index < sets[set].cPropertyInfos; ++index)
						if (IsEqualGUID(&sets[set].guidPropertySet, group) && sets[set].rgPropertyInfos[index].dwPropertyID == id)
							type = sets[set].rgPropertyInfos[index].vtType;
			}
		if (!group) {
			status = add_extended(&extended, from);
			continue;
		}
		if (id == DBPROP_INIT_PROVIDERSTRING && IsEqualGUID(group, &DBPROPSET_DBINIT)) {
			const int before = SysStringLen(extended);
			BSTR whole = SysAllocStringLen(NULL, before + lstrlenW(from->value) + 1);
			if (whole) {
				lstrcpyW(whole, before ? extended : L"");
				lstrcatW(whole, from->value);
				SysFreeString(extended);
				extended = whole;
			}
			status = whole ? S_OK : E_OUTOFMEMORY;
			continue;
		}
		status = make_value(id, from->value, type & ~VT_VECTOR, &value);
		if (SUCCEEDED(status)) {
			/* A provider that knows no services stays without them. */
			const HRESULT set_status = set_property(properties, group, id, &value);
			if (FAILED(set_status) && id != DBPROP_INIT_OLEDBSERVICES)
				status = set_status;
			VariantClear(&value);
		}
	}
	if (extended && SUCCEEDED(status)) {
		VARIANT value;
		V_VT(&value) = VT_BSTR;
		V_BSTR(&value) = SysAllocString(extended);
		status = set_property(properties, &DBPROPSET_DBINIT, DBPROP_INIT_PROVIDERSTRING, &value);
		VariantClear(&value);
	}
	SysFreeString(extended);
	free_infos(sets, count, texts);
	IDBProperties_Release(properties);
	return status;
}

/* the interface */

static HRESULT WINAPI init_QueryInterface(IDataInitialize *face, REFIID riid, void **out)
{
	initializer *const self = CONTAINING_RECORD(face, initializer, face);
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDataInitialize) ? (void *)&self->face :
		IsEqualGUID(riid, &IID_IDBPromptInitialize) ? (void *)&self->prompt : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI init_AddRef(IDataInitialize *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, initializer, face)->references); }

static ULONG WINAPI init_Release(IDataInitialize *face)
{
	initializer *const self = CONTAINING_RECORD(face, initializer, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI init_GetDataSource(IDataInitialize *face, IUnknown *outer, DWORD context, LPCOLESTR text, REFIID riid, IUnknown **source)
{
	const BOOL given = source && *source;
	assignments list;
	CLSID provider;
	IUnknown *made = NULL;
	HRESULT status;
	if (!source)
		return E_INVALIDARG;
	if (FAILED(status = parse(text, &list)))
		return report(status, &IID_IDataInitialize, NULL);
	if (given) {
		/* The program has the data source already, and wants it set up. */
		status = IUnknown_QueryInterface(*source, riid, (void **)&made);
	} else if (SUCCEEDED(status = find_provider(find_value(&list, L"Provider"), &provider))) {
		status = CoCreateInstance(&provider, outer, context ? context : CLSCTX_INPROC_SERVER, riid, (void **)&made);
		if (status == REGDB_E_CLASSNOTREG)
			report(status, &IID_IDataInitialize, NULL);
	} else {
		report(status, &IID_IDataInitialize, NULL);
	}
	if (SUCCEEDED(status))
		status = apply(made, &list);
	free_assignments(&list);
	if (SUCCEEDED(status) && !given)
		*source = made;
	else if (made)
		IUnknown_Release(made);
	return status;
}

/* A value goes into quotes when it holds what would end it. */
static BOOL needs_quotes(const WCHAR *text)
{
	const int length = lstrlenW(text);
	int index;
	for (index = 0; index < length; ++index)
		if (text[index] == ';' || text[index] == '"' || text[index] == '\'')
			return TRUE;
	return length && (blank(*text) || blank(text[length - 1]));
}

typedef struct {
	WCHAR *text;
	int length, room;
} growing;

static BOOL add_text(growing *out, const WCHAR *text)
{
	const int length = lstrlenW(text);
	if (out->length + length >= out->room) {
		const int room = (out->length + length + 64) * 2;
		WCHAR *const made = CoTaskMemAlloc(room * sizeof(WCHAR));
		if (!made)
			return FALSE;
		CopyMemory(made, out->text, out->length * sizeof(WCHAR));
		CoTaskMemFree(out->text);
		out->text = made;
		out->room = room;
	}
	lstrcpyW(out->text + out->length, text);
	out->length += length;
	return TRUE;
}

static BOOL add_assignment(growing *out, const WCHAR *name, const WCHAR *value)
{
	const BOOL quotes = needs_quotes(value);
	if ((out->length && !add_text(out, L";")) || !add_text(out, name) || !add_text(out, L"=") || (quotes && !add_text(out, L"\"")))
		return FALSE;
	for (; *value; ++value) {
		const WCHAR letter[3] = {*value, quotes && *value == '"' ? '"' : 0, 0};
		if (!add_text(out, letter))
			return FALSE;
	}
	return !quotes || add_text(out, L"\"");
}

static HRESULT WINAPI init_GetInitializationString(IDataInitialize *face, IUnknown *source, boolean password, LPOLESTR *out)
{
	const DBPROPIDSET wanted = {NULL, 0, DBPROPSET_DBINITALL};
	growing made = {NULL, 0, 0};
	IDBProperties *properties = NULL;
	DBPROPINFOSET *infos = NULL;
	DBPROPSET *values = NULL;
	WCHAR *texts = NULL, *name = NULL;
	ULONG info_count = 0, count = 0, set, index, info_set, info;
	IPersist *persist = NULL;
	CLSID provider;
	BOOL whole = TRUE;
	HRESULT status;
	if (!source || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (SUCCEEDED(IUnknown_QueryInterface(source, &IID_IPersist, (void **)&persist))) {
		if (SUCCEEDED(IPersist_GetClassID(persist, &provider))) {
			WCHAR id[40];
			if (FAILED(ProgIDFromCLSID(&provider, &name)))
				name = NULL;
			StringFromGUID2(&provider, id, ARRAYSIZE(id));
			whole = add_assignment(&made, L"Provider", name ? name : id);
			CoTaskMemFree(name);
		}
		IPersist_Release(persist);
	}
	if (FAILED(status = IUnknown_QueryInterface(source, &IID_IDBProperties, (void **)&properties)))
		goto done;
	if (FAILED(IDBProperties_GetPropertyInfo(properties, 1, &wanted, &info_count, &infos, &texts)))
		info_count = 0;
	status = IDBProperties_GetProperties(properties, 1, &wanted, &count, &values);
	for (set = 0; set < count; ++set)
		for (index = 0; index < values[set].cProperties; ++index) {
			DBPROP *const property = values[set].rgProperties + index;
			const WCHAR *label = NULL;
			VARIANT text;
			VariantInit(&text);
			for (info_set = 0; info_set < info_count && !label; ++info_set)
				for (info = 0; info < infos[info_set].cPropertyInfos && !label; ++info)
					if (IsEqualGUID(&infos[info_set].guidPropertySet, &values[set].guidPropertySet) &&
						infos[info_set].rgPropertyInfos[info].dwPropertyID == property->dwPropertyID)
						label = infos[info_set].rgPropertyInfos[info].pwszDescription;
			if (whole && label && V_VT(&property->vValue) != VT_EMPTY && property->dwStatus == DBPROPSTATUS_OK &&
				property->dwPropertyID != DBPROP_INIT_HWND && property->dwPropertyID != DBPROP_INIT_PROMPT &&
				(password || property->dwPropertyID != DBPROP_AUTH_PASSWORD) &&
				SUCCEEDED(VariantChangeType(&text, &property->vValue, VARIANT_ALPHABOOL, VT_BSTR)) && V_BSTR(&text) && *V_BSTR(&text))
				whole = add_assignment(&made, label, V_BSTR(&text));
			VariantClear(&text);
			VariantClear(&property->vValue);
		}
	for (set = 0; set < count; ++set)
		CoTaskMemFree(values[set].rgProperties);
	CoTaskMemFree(values);
	free_infos(infos, info_count, texts);
	IDBProperties_Release(properties);
	if (SUCCEEDED(status) || status == DB_E_ERRORSOCCURRED)
		status = whole && (made.text || add_text(&made, L"")) ? S_OK : E_OUTOFMEMORY;
done:
	if (SUCCEEDED(status))
		*out = made.text;
	else
		CoTaskMemFree(made.text);
	return status;
}

static HRESULT WINAPI init_CreateDBInstance(IDataInitialize *face, REFCLSID provider, IUnknown *outer, DWORD context, LPOLESTR reserved, REFIID riid,
	IUnknown **source)
{
	return source ? CoCreateInstance(provider, outer, context, riid, (void **)source) : E_INVALIDARG;
}

static HRESULT WINAPI init_CreateDBInstanceEx(IDataInitialize *face, REFCLSID provider, IUnknown *outer, DWORD context, LPOLESTR reserved,
	COSERVERINFO *server, ULONG count, MULTI_QI *results)
{
	return CoCreateInstanceEx(provider, outer, context, server, count, results);
}

/* The file is UTF-16 with a mark in front: "[oledb]", a line of remarks, and the string. */
static HRESULT WINAPI init_LoadStringFromStorage(IDataInitialize *face, LPCOLESTR path, LPOLESTR *out)
{
	HRESULT status = STG_E_FILENOTFOUND;
	WCHAR *whole, *line, *end;
	DWORD size, read = 0;
	HANDLE file;
	if (!path || !out)
		return E_INVALIDARG;
	*out = NULL;
	file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return report(status, &IID_IDataInitialize, L"The data link file could not be opened.");
	size = GetFileSize(file, NULL);
	whole = size < 0x100000 ? allocate(size + 2 * sizeof(WCHAR)) : NULL;
	if (whole && ReadFile(file, whole, size, &read, NULL) && *whole == 0xfeff) {
		status = DB_E_BADINITSTRING;
		for (line = whole + 1; *line; line = end) {
			while (blank(*line))
				++line;
			for (end = line; *end && *end != '\r' && *end != '\n';)
				++end;
			if (*line && *line != '[' && *line != ';') {
				if ((*out = CoTaskMemAlloc((end - line + 1) * sizeof(WCHAR)))) {
					lstrcpynW(*out, line, (int)(end - line) + 1);
					status = S_OK;
				}
				break;
			}
		}
	}
	release_memory(whole);
	CloseHandle(file);
	return status;
}

static HRESULT WINAPI init_WriteStringToStorage(IDataInitialize *face, LPCOLESTR path, LPCOLESTR text, DWORD disposition)
{
	static const WCHAR head[] = L"\xfeff[oledb]\r\n; Everything after this line is an OLE DB initstring\r\n";
	DWORD written;
	HANDLE file;
	BOOL whole;
	if (!path || !text)
		return E_INVALIDARG;
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return GetLastError() == ERROR_FILE_EXISTS ? STG_E_FILEALREADYEXISTS : HRESULT_FROM_WIN32(GetLastError());
	whole = WriteFile(file, head, sizeof head - sizeof(WCHAR), &written, NULL) &&
		WriteFile(file, text, lstrlenW(text) * sizeof(WCHAR), &written, NULL) && WriteFile(file, L"\r\n", 2 * sizeof(WCHAR), &written, NULL);
	CloseHandle(file);
	return whole ? S_OK : STG_E_WRITEFAULT;
}

static IDataInitializeVtbl init_methods = {init_QueryInterface, init_AddRef, init_Release, init_GetDataSource, init_GetInitializationString,
	init_CreateDBInstance, init_CreateDBInstanceEx, init_LoadStringFromStorage, init_WriteStringToStorage};

static HRESULT WINAPI prompt_QueryInterface(IDBPromptInitialize *face, REFIID riid, void **out)
{
	return init_QueryInterface(&CONTAINING_RECORD(face, initializer, prompt)->face, riid, out);
}

static ULONG WINAPI prompt_AddRef(IDBPromptInitialize *face) { return init_AddRef(&CONTAINING_RECORD(face, initializer, prompt)->face); }

static ULONG WINAPI prompt_Release(IDBPromptInitialize *face) { return init_Release(&CONTAINING_RECORD(face, initializer, prompt)->face); }

/* The provider asks for what it needs itself: the one that is given, or that of ODBC, which lets the user choose among its sources. */
static HRESULT WINAPI prompt_PromptDataSource(IDBPromptInitialize *face, IUnknown *outer, HWND parent, DBPROMPTOPTIONS options, ULONG filter_count,
	DBSOURCETYPE *filters, LPCOLESTR providers, REFIID riid, IUnknown **source)
{
	const BOOL given = source && *source;
	IDBProperties *properties = NULL;
	IDBInitialize *starter = NULL;
	IUnknown *made = NULL;
	VARIANT value;
	HRESULT status;
	if (!source)
		return E_INVALIDARG;
	status = given ? IUnknown_QueryInterface(*source, riid, (void **)&made) : CoCreateInstance(&CLSID_MSDASQL, outer, CLSCTX_INPROC_SERVER, riid, (void **)&made);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = IUnknown_QueryInterface(made, &IID_IDBProperties, (void **)&properties))) {
		V_VT(&value) = VT_I2;
		V_I2(&value) = DBPROMPT_PROMPT;
		set_property(properties, &DBPROPSET_DBINIT, DBPROP_INIT_PROMPT, &value);
#ifdef _WIN64
		V_VT(&value) = VT_I8;
		V_I8(&value) = (LONGLONG)(LONG_PTR)parent;
#else
		V_VT(&value) = VT_I4;
		V_I4(&value) = (LONG)(LONG_PTR)parent;
#endif
		set_property(properties, &DBPROPSET_DBINIT, DBPROP_INIT_HWND, &value);
		if (SUCCEEDED(status = IUnknown_QueryInterface(made, &IID_IDBInitialize, (void **)&starter))) {
			status = IDBInitialize_Initialize(starter);
			/* What the user chose stays in the properties, and the program connects. */
			if (SUCCEEDED(status))
				IDBInitialize_Uninitialize(starter);
			IDBInitialize_Release(starter);
		}
		V_VT(&value) = VT_I2;
		V_I2(&value) = DBPROMPT_NOPROMPT;
		set_property(properties, &DBPROPSET_DBINIT, DBPROP_INIT_PROMPT, &value);
		IDBProperties_Release(properties);
	}
	if (SUCCEEDED(status) && !given)
		*source = made;
	else
		IUnknown_Release(made);
	return status;
}

static HRESULT WINAPI prompt_PromptFileName(IDBPromptInitialize *face, HWND parent, DBPROMPTOPTIONS options, LPCOLESTR folder, LPCOLESTR file, LPOLESTR *out)
{
	WCHAR path[MAX_PATH] = L"";
	OPENFILENAMEW dialog = {.lStructSize = sizeof dialog, .hwndOwner = parent, .lpstrFilter = L"Microsoft Data Links (*.udl)\0*.udl\0", .lpstrFile = path,
		.nMaxFile = MAX_PATH, .lpstrInitialDir = folder, .Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY, .lpstrDefExt = L"udl"};
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (file)
		lstrcpynW(path, file, MAX_PATH);
	if (!GetOpenFileNameW(&dialog))
		return DB_E_CANCELED;
	if (!(*out = CoTaskMemAlloc((lstrlenW(path) + 1) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, path);
	return S_OK;
}

static IDBPromptInitializeVtbl prompt_methods = {prompt_QueryInterface, prompt_AddRef, prompt_Release, prompt_PromptDataSource, prompt_PromptFileName};

HRESULT create_initializer(IUnknown *outer, REFIID riid, void **out)
{
	initializer *self;
	HRESULT status;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!(self = allocate(sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &init_methods;
	self->prompt.lpVtbl = &prompt_methods;
	self->references = 1;
	InterlockedIncrement(&objects);
	status = init_QueryInterface(&self->face, riid, out);
	init_Release(&self->face);
	return status;
}
