/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the transforms programs register, for the machine in the registry or for their own process, and
 * the search among them. The machine's lie under HKEY_CLASSES_ROOT\MediaFoundation\Transforms, each under its class identifier without
 * braces, and Categories\<category>\<class> names those of each category. */
#include "mfplat.h"
#include "mfactivate.h"
#include "../../nt/raven_media.h"

#define EXPORT __declspec(dllexport)
#define TRANSFORMS L"MediaFoundation\\Transforms\\"
#define CATEGORIES L"MediaFoundation\\Transforms\\Categories\\"

enum { TAKES, MAKES, GUID_TEXT = 37, KINDS = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE };

typedef struct transform {
	struct transform *next;
	CLSID id;
	GUID category;
	WCHAR *name;
	UINT32 flags;
	/* What it takes and what it makes. */
	MFT_REGISTER_TYPE_INFO *types[2];
	UINT32 counts[2];
	IMFAttributes *attributes;
	/* Makes a transform of this process; without it COM does, from the class. */
	IClassFactory *factory;
} transform;

/* Those of this process, the last registered first. */
static SRWLOCK lock = SRWLOCK_INIT;
static transform *locals;

/* ---- one of them ---- */

static void free_transform(transform *self)
{
	if (self->factory)
		IClassFactory_Release(self->factory);
	if (self->attributes)
		IMFAttributes_Release(self->attributes);
	CoTaskMemFree(self->name);
	CoTaskMemFree(self->types[TAKES]);
	CoTaskMemFree(self->types[MAKES]);
	CoTaskMemFree(self);
}

static void free_transforms(transform *first)
{
	while (first) {
		transform *const next = first->next;
		free_transform(first);
		first = next;
	}
}

static void *copy(const void *bytes, SIZE_T size)
{
	void *const made = CoTaskMemAlloc(size ? size : 1);
	if (made && size)
		memcpy(made, bytes, size);
	return made;
}

static transform *new_transform(REFCLSID id, REFGUID category, const WCHAR *name, UINT32 flags, const MFT_REGISTER_TYPE_INFO *const types[2],
	const UINT32 counts[2])
{
	transform *const self = CoTaskMemAlloc(sizeof *self);
	unsigned side;
	if (!self)
		return NULL;
	memset(self, 0, sizeof *self);
	self->id = *id;
	self->category = *category;
	self->flags = flags;
	self->name = copy(name, (lstrlenW(name) + 1) * sizeof *name);
	for (side = TAKES; side <= MAKES; ++side) {
		self->counts[side] = counts[side];
		self->types[side] = copy(types[side], counts[side] * sizeof *types[side]);
	}
	if (self->name && self->types[TAKES] && self->types[MAKES])
		return self;
	free_transform(self);
	return NULL;
}

/* ---- those of the machine ---- */

static WCHAR *put_guid(WCHAR *out, REFGUID id)
{
	WCHAR braced[GUID_TEXT + 2];
	StringFromGUID2(id, braced, GUID_TEXT + 2);
	lstrcpynW(out, braced + 1, GUID_TEXT);
	return out + GUID_TEXT - 1;
}

static void class_key(WCHAR *out, const WCHAR *root, REFGUID first, REFGUID second)
{
	lstrcpyW(out, root);
	out = put_guid(out + lstrlenW(out), first);
	if (second) {
		*out++ = L'\\';
		put_guid(out, second);
	}
}

static BOOL read_guid(const WCHAR *text, GUID *out)
{
	WCHAR braced[GUID_TEXT + 2] = L"{";
	if (lstrlenW(text) != GUID_TEXT - 1)
		return FALSE;
	lstrcatW(braced, text);
	lstrcatW(braced, L"}");
	return SUCCEEDED(CLSIDFromString(braced, out));
}

/* A value of a key in memory of the caller's, NULL where there is none. */
static void *read_value(HKEY key, const WCHAR *name, DWORD wanted, DWORD *size)
{
	DWORD type = 0;
	void *value;
	*size = 0;
	if (RegQueryValueExW(key, name, NULL, &type, NULL, size) || type != wanted || !(value = CoTaskMemAlloc(*size + sizeof(WCHAR))))
		return NULL;
	if (RegQueryValueExW(key, name, NULL, NULL, value, size)) {
		CoTaskMemFree(value);
		return NULL;
	}
	*(WCHAR *)((BYTE *)value + (*size & ~1u)) = 0;
	return value;
}

static HRESULT read_transform(REFCLSID id, transform **out)
{
	static const WCHAR *const names[2] = {L"InputTypes", L"OutputTypes"};
	WCHAR path[sizeof TRANSFORMS + GUID_TEXT];
	transform *self;
	DWORD size;
	unsigned side;
	void *value;
	LSTATUS failed;
	HKEY key;
	class_key(path, TRANSFORMS, id, NULL);
	if ((failed = RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key)))
		return HRESULT_FROM_WIN32(failed);
	if (!(self = CoTaskMemAlloc(sizeof *self))) {
		RegCloseKey(key);
		return E_OUTOFMEMORY;
	}
	memset(self, 0, sizeof *self);
	self->id = *id;
	self->name = read_value(key, NULL, REG_SZ, &size);
	for (side = TAKES; side <= MAKES; ++side) {
		self->types[side] = read_value(key, names[side], REG_BINARY, &size);
		self->counts[side] = self->types[side] ? size / sizeof *self->types[side] : 0;
	}
	if ((value = read_value(key, L"MFTFlags", REG_DWORD, &size))) {
		self->flags = *(DWORD *)value;
		CoTaskMemFree(value);
	}
	if ((value = read_value(key, L"Attributes", REG_BINARY, &size))) {
		if (SUCCEEDED(MFCreateAttributes(&self->attributes, 1)))
			MFInitAttributesFromBlob(self->attributes, value, size);
		CoTaskMemFree(value);
	}
	RegCloseKey(key);
	*out = self;
	return S_OK;
}

static LSTATUS write_transform(HKEY key, const transform *self)
{
	LSTATUS failed = RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)self->name, (lstrlenW(self->name) + 1) * sizeof(WCHAR));
	UINT8 *bytes;
	UINT32 size;
	if (!failed && self->counts[TAKES])
		failed = RegSetValueExW(key, L"InputTypes", 0, REG_BINARY, (const BYTE *)self->types[TAKES], self->counts[TAKES] * sizeof(MFT_REGISTER_TYPE_INFO));
	if (!failed && self->counts[MAKES])
		failed = RegSetValueExW(key, L"OutputTypes", 0, REG_BINARY, (const BYTE *)self->types[MAKES], self->counts[MAKES] * sizeof(MFT_REGISTER_TYPE_INFO));
	if (!failed && self->flags)
		failed = RegSetValueExW(key, L"MFTFlags", 0, REG_DWORD, (const BYTE *)&self->flags, sizeof self->flags);
	if (failed || !self->attributes || FAILED(MFGetAttributesAsBlobSize(self->attributes, &size)))
		return failed;
	if (!(bytes = CoTaskMemAlloc(size)))
		return ERROR_OUTOFMEMORY;
	if (SUCCEEDED(MFGetAttributesAsBlob(self->attributes, bytes, size)))
		failed = RegSetValueExW(key, L"Attributes", 0, REG_BINARY, bytes, size);
	CoTaskMemFree(bytes);
	return failed;
}

static LSTATUS store_transform(const transform *self)
{
	WCHAR path[sizeof CATEGORIES + 2 * GUID_TEXT];
	LSTATUS failed;
	HKEY key;
	class_key(path, TRANSFORMS, &self->id, NULL);
	RegDeleteTreeW(HKEY_CLASSES_ROOT, path);
	if ((failed = RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)))
		return failed;
	failed = write_transform(key, self);
	RegCloseKey(key);
	class_key(path, CATEGORIES, &self->category, &self->id);
	if (failed || (failed = RegCreateKeyExW(HKEY_CLASSES_ROOT, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)))
		return failed;
	RegCloseKey(key);
	return ERROR_SUCCESS;
}

static BOOL valid_types(const MFT_REGISTER_TYPE_INFO *types, UINT32 count) { return types || !count; }

EXPORT HRESULT WINAPI MFTRegister(CLSID id, GUID category, LPWSTR name, UINT32 flags, UINT32 inputs, MFT_REGISTER_TYPE_INFO *input_types,
	UINT32 outputs, MFT_REGISTER_TYPE_INFO *output_types, IMFAttributes *attributes)
{
	transform *self;
	LSTATUS failed;
	if (!name || !*name || !valid_types(input_types, inputs) || !valid_types(output_types, outputs))
		return E_INVALIDARG;
	if (!(self = new_transform(&id, &category, name, flags, (const MFT_REGISTER_TYPE_INFO *const[2]){input_types, output_types}, (const UINT32[2]){inputs, outputs})))
		return E_OUTOFMEMORY;
	if ((self->attributes = attributes))
		IMFAttributes_AddRef(attributes);
	failed = store_transform(self);
	free_transform(self);
	return HRESULT_FROM_WIN32(failed);
}

EXPORT HRESULT WINAPI MFTUnregister(CLSID id)
{
	WCHAR path[sizeof CATEGORIES + 2 * GUID_TEXT], name[GUID_TEXT];
	DWORD index;
	HKEY key;
	class_key(path, TRANSFORMS, &id, NULL);
	RegDeleteTreeW(HKEY_CLASSES_ROOT, path);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"MediaFoundation\\Transforms\\Categories", 0, KEY_READ, &key))
		return S_OK;
	for (index = 0; !RegEnumKeyW(key, index, name, GUID_TEXT); ++index) {
		GUID category;
		if (!read_guid(name, &category))
			continue;
		class_key(path, CATEGORIES, &category, &id);
		RegDeleteKeyW(HKEY_CLASSES_ROOT, path);
	}
	RegCloseKey(key);
	return S_OK;
}

EXPORT HRESULT WINAPI MFTGetInfo(CLSID id, LPWSTR *name, MFT_REGISTER_TYPE_INFO **input_types, UINT32 *inputs, MFT_REGISTER_TYPE_INFO **output_types,
	UINT32 *outputs, IMFAttributes **attributes)
{
	MFT_REGISTER_TYPE_INFO **const types[2] = {input_types, output_types};
	UINT32 *const counts[2] = {inputs, outputs};
	transform *self;
	unsigned side;
	const HRESULT status = read_transform(&id, &self);
	if (FAILED(status))
		return status;
	if (name) {
		*name = self->name;
		self->name = NULL;
	}
	for (side = TAKES; side <= MAKES; ++side) {
		if (counts[side])
			*counts[side] = self->counts[side];
		if (types[side]) {
			*types[side] = self->types[side];
			self->types[side] = NULL;
		}
	}
	if (attributes) {
		*attributes = self->attributes;
		self->attributes = NULL;
	}
	free_transform(self);
	return S_OK;
}

/* ---- those of the process ---- */

static HRESULT add_local(IClassFactory *factory, REFCLSID id, REFGUID category, LPCWSTR name, UINT32 flags, UINT32 inputs,
	const MFT_REGISTER_TYPE_INFO *input_types, UINT32 outputs, const MFT_REGISTER_TYPE_INFO *output_types)
{
	transform *self;
	if (!valid_types(input_types, inputs) || !valid_types(output_types, outputs))
		return E_INVALIDARG;
	if (!(self = new_transform(id, category, name ? name : L"", flags, (const MFT_REGISTER_TYPE_INFO *const[2]){input_types, output_types},
		(const UINT32[2]){inputs, outputs})))
		return E_OUTOFMEMORY;
	if ((self->factory = factory))
		IClassFactory_AddRef(factory);
	AcquireSRWLockExclusive(&lock);
	self->next = locals;
	locals = self;
	ReleaseSRWLockExclusive(&lock);
	return S_OK;
}

/* Takes out the one of a factory or of a class, or all when neither is given. */
static HRESULT remove_locals(IClassFactory *factory, const CLSID *id)
{
	transform *removed = NULL, **at = &locals;
	AcquireSRWLockExclusive(&lock);
	while (*at) {
		transform *const each = *at;
		if ((factory && each->factory != factory) || (id && (each->factory || !guid_equal(&each->id, id)))) {
			at = &each->next;
			continue;
		}
		*at = each->next;
		each->next = removed;
		removed = each;
		if (factory || id)
			break;
	}
	ReleaseSRWLockExclusive(&lock);
	if (!removed && (factory || id))
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	free_transforms(removed);
	return S_OK;
}

EXPORT HRESULT WINAPI MFTRegisterLocal(IClassFactory *factory, REFGUID category, LPCWSTR name, UINT32 flags, UINT32 inputs,
	const MFT_REGISTER_TYPE_INFO *input_types, UINT32 outputs, const MFT_REGISTER_TYPE_INFO *output_types)
{
	static const CLSID none;
	return factory ? add_local(factory, &none, category, name, flags, inputs, input_types, outputs, output_types) : E_INVALIDARG;
}

EXPORT HRESULT WINAPI MFTRegisterLocalByCLSID(REFCLSID id, REFGUID category, LPCWSTR name, UINT32 flags, UINT32 inputs,
	const MFT_REGISTER_TYPE_INFO *input_types, UINT32 outputs, const MFT_REGISTER_TYPE_INFO *output_types)
{
	return add_local(NULL, id, category, name, flags, inputs, input_types, outputs, output_types);
}

EXPORT HRESULT WINAPI MFTUnregisterLocal(IClassFactory *factory) { return remove_locals(factory, NULL); }
EXPORT HRESULT WINAPI MFTUnregisterLocalByCLSID(CLSID id) { return remove_locals(NULL, &id); }

/* ---- the search ---- */

typedef struct {
	const GUID *category;
	UINT32 flags;
	/* What it must take and make; NULL for anything. */
	const MFT_REGISTER_TYPE_INFO *types[2];
	/* Attributes it must have been registered with; NULL for none. */
	IMFAttributes *attributes;
} search;

static BOOL found(const search *wanted, const transform *self)
{
	const UINT32 kind = self->flags & KINDS, own = MFT_ENUM_FLAG_FIELDOFUSE | MFT_ENUM_FLAG_TRANSCODE_ONLY;
	WINBOOL same = TRUE;
	unsigned side;
	/* A hardware transform is asynchronous too, and only looked for as hardware. Those with restrictions must be asked for. */
	if (!(wanted->flags & (kind & MFT_ENUM_FLAG_HARDWARE ? MFT_ENUM_FLAG_HARDWARE : kind ? kind : MFT_ENUM_FLAG_SYNCMFT)) ||
		self->flags & own & ~wanted->flags)
		return FALSE;
	for (side = TAKES; side <= MAKES; ++side) {
		UINT32 index = 0;
		while (wanted->types[side] && index < self->counts[side] && memcmp(&self->types[side][index], wanted->types[side], sizeof *wanted->types[side]))
			++index;
		if (wanted->types[side] && index == self->counts[side])
			return FALSE;
	}
	if (wanted->attributes)
		same = self->attributes && SUCCEEDED(IMFAttributes_Compare(wanted->attributes, self->attributes, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &same)) && same;
	return same;
}

/* Copies those of the process that are looked for to the end of a list. */
static HRESULT find_locals(const search *wanted, transform ***end)
{
	const transform *each;
	HRESULT status = S_OK;
	AcquireSRWLockShared(&lock);
	for (each = locals; each; each = each->next) {
		transform *made;
		if (!guid_equal(&each->category, wanted->category) || !found(wanted, each))
			continue;
		if (!(made = new_transform(&each->id, &each->category, each->name, each->flags, (const MFT_REGISTER_TYPE_INFO *const *)each->types, each->counts))) {
			status = E_OUTOFMEMORY;
			break;
		}
		if ((made->factory = each->factory))
			IClassFactory_AddRef(made->factory);
		**end = made;
		*end = &made->next;
	}
	ReleaseSRWLockShared(&lock);
	return status;
}

/* Raven's own encoders work where the host has one for them, which is asked once. */
static BOOL works(REFCLSID id)
{
	static const struct {
		CLSID id;
		UINT32 format;
	} encoders[] = {
		{{0x6ca50344, 0x051a, 0x4ded, {0x97, 0x79, 0xa4, 0x33, 0x05, 0x16, 0x5e, 0x35}}, RAVEN_MEDIA_H264},
		{{0xf2f84074, 0x8bca, 0x40bd, {0x91, 0x59, 0xe8, 0x80, 0xf6, 0x73, 0xdd, 0x3b}}, RAVEN_MEDIA_H265},
	};
	static LONG known[ARRAYSIZE(encoders)];
	const RavenMediaEncoding how = {0};
	RavenMediaTrack track = {{TRUE, RAVEN_MEDIA_NV12, 320, 240, 25, 1}, {TRUE, 0, 320, 240, 25, 1}};
	HANDLE news, media;
	unsigned index = 0;
	while (index < ARRAYSIZE(encoders) && !guid_equal(&encoders[index].id, id))
		++index;
	if (index == ARRAYSIZE(encoders))
		return TRUE;
	if (!known[index] && (news = CreateEventW(NULL, FALSE, FALSE, NULL))) {
		track.kept.format = encoders[index].format;
		track.kept.bits_per_second = 1000000;
		if ((media = RavenMediaEncode(&track, &how, news)))
			RavenMediaClose(media);
		InterlockedExchange(&known[index], media ? 1 : -1);
		CloseHandle(news);
	}
	return known[index] > 0;
}

static void find_registered(const search *wanted, transform ***end)
{
	WCHAR path[sizeof CATEGORIES + GUID_TEXT], name[GUID_TEXT];
	DWORD index;
	HKEY key;
	class_key(path, CATEGORIES, wanted->category, NULL);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key))
		return;
	for (index = 0; !RegEnumKeyW(key, index, name, GUID_TEXT); ++index) {
		transform *each;
		CLSID id;
		if (!read_guid(name, &id) || FAILED(read_transform(&id, &each)))
			continue;
		each->category = *wanted->category;
		if (!found(wanted, each) || !works(&each->id)) {
			free_transform(each);
			continue;
		}
		**end = each;
		*end = &each->next;
	}
	RegCloseKey(key);
}

static HRESULT make_transform(IMFAttributes *attributes, IUnknown *with, IUnknown **out)
{
	CLSID id;
	HRESULT status;
	if (with)
		return IClassFactory_CreateInstance((IClassFactory *)with, NULL, &IID_IMFTransform, (void **)out);
	if (FAILED(status = IMFAttributes_GetGUID(attributes, &MFT_TRANSFORM_CLSID_Attribute, &id)))
		return status;
	return CoCreateInstance(&id, NULL, CLSCTX_INPROC_SERVER, &IID_IMFTransform, (void **)out);
}

static void shut_transform(IUnknown *made)
{
	IMFShutdown *shutdown;
	if (FAILED(IUnknown_QueryInterface(made, &IID_IMFShutdown, (void **)&shutdown)))
		return;
	IMFShutdown_Shutdown(shutdown);
	IMFShutdown_Release(shutdown);
}

static HRESULT activate_of(const transform *self, IMFActivate **out)
{
	static const maker transforms = {make_transform, shut_transform};
	HRESULT status = make_activate(self->attributes, &transforms, (IUnknown *)self->factory, out);
	if (FAILED(status))
		return status;
	IMFActivate_SetUINT32(*out, &MF_TRANSFORM_FLAGS_Attribute, self->flags);
	IMFActivate_SetGUID(*out, &MF_TRANSFORM_CATEGORY_Attribute, &self->category);
	if (!self->factory)
		IMFActivate_SetGUID(*out, &MFT_TRANSFORM_CLSID_Attribute, &self->id);
	if (self->name && *self->name)
		IMFActivate_SetString(*out, &MFT_FRIENDLY_NAME_Attribute, self->name);
	if (self->counts[TAKES])
		IMFActivate_SetBlob(*out, &MFT_INPUT_TYPES_Attributes, (const UINT8 *)self->types[TAKES], self->counts[TAKES] * sizeof *self->types[TAKES]);
	if (self->counts[MAKES])
		IMFActivate_SetBlob(*out, &MFT_OUTPUT_TYPES_Attributes, (const UINT8 *)self->types[MAKES], self->counts[MAKES] * sizeof *self->types[MAKES]);
	return S_OK;
}

static UINT32 length(const transform *list)
{
	UINT32 count = 0;
	for (; list; list = list->next)
		++count;
	return count;
}

EXPORT HRESULT WINAPI MFTEnum2(GUID category, UINT32 flags, const MFT_REGISTER_TYPE_INFO *input_type, const MFT_REGISTER_TYPE_INFO *output_type,
	IMFAttributes *attributes, IMFActivate ***activates, UINT32 *count)
{
	const search wanted = {&category, flags ? flags : MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT, {input_type, output_type}, NULL};
	transform *list = NULL, **end = &list, *each;
	HRESULT status = S_OK;
	UINT32 room;
	if (!activates || !count)
		return E_INVALIDARG;
	*activates = NULL;
	*count = 0;
	/* Those of the process come first. */
	if (wanted.flags & MFT_ENUM_FLAG_LOCALMFT)
		status = find_locals(&wanted, &end);
	if (SUCCEEDED(status))
		find_registered(&wanted, &end);
	if (SUCCEEDED(status) && (room = length(list)) && !(*activates = CoTaskMemAlloc(room * sizeof **activates)))
		status = E_OUTOFMEMORY;
	for (each = list; SUCCEEDED(status) && each; each = each->next)
		if (SUCCEEDED(status = activate_of(each, &(*activates)[*count])))
			++*count;
	free_transforms(list);
	if (FAILED(status)) {
		while (*count) {
			IMFActivate *const last = (*activates)[--*count];
			IMFActivate_Release(last);
		}
		CoTaskMemFree(*activates);
		*activates = NULL;
	}
	return status;
}

EXPORT HRESULT WINAPI MFTEnumEx(GUID category, UINT32 flags, const MFT_REGISTER_TYPE_INFO *input_type, const MFT_REGISTER_TYPE_INFO *output_type,
	IMFActivate ***activates, UINT32 *count)
{
	return MFTEnum2(category, flags, input_type, output_type, NULL, activates, count);
}

/* The older question, answered with class identifiers: the machine's synchronous transforms. */
EXPORT HRESULT WINAPI MFTEnum(GUID category, UINT32 flags, MFT_REGISTER_TYPE_INFO *input_type, MFT_REGISTER_TYPE_INFO *output_type,
	IMFAttributes *attributes, CLSID **classes, UINT32 *count)
{
	const search wanted = {&category, MFT_ENUM_FLAG_SYNCMFT, {input_type, output_type}, attributes};
	transform *list = NULL, **end = &list, *each;
	UINT32 room;
	if (!classes || !count)
		return E_INVALIDARG;
	*classes = NULL;
	*count = 0;
	find_registered(&wanted, &end);
	if ((room = length(list)) && (*classes = CoTaskMemAlloc(room * sizeof **classes)))
		for (each = list; each; each = each->next)
			(*classes)[(*count)++] = each->id;
	free_transforms(list);
	return room && !*classes ? E_OUTOFMEMORY : S_OK;
}
