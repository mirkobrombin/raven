/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven HLSL compiler component: d3dcompiler_47.dll for programs that compile their shaders at run time.
 *
 * The compiler itself lives in the runtime (native/shader). This component packs each call into a request for it through
 * ravenhost.dll and turns the answer back into blobs. An #include stops a compile: the runtime names the file it needs, the component
 * opens it through the program's ID3DInclude (or from disk for D3D_COMPILE_STANDARD_FILE_INCLUDE) and asks again with every file read so
 * far attached. Reflection is read here, from the RDEF, signature and shader chunks of the container. */
#define INITGUID
#include <stddef.h>
#include "component.h"

size_t length_of(const char *text)
{
	size_t length = 0;
	while (text[length])
		++length;
	return length;
}

BOOL same_text(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return *a == *b;
}

HRESULT unimplemented(const char *name)
{
	char text[128];
	size_t at = 0, length;
	const char *part[] = {"d3dcompiler: ", name, " is not implemented"};
	int index;
	for (index = 0; index < 3; ++index)
		for (length = 0; part[index][length] && at < sizeof(text) - 1; ++length)
			text[at++] = part[index][length];
	text[at] = 0;
	RavenTrace(text);
	return E_NOTIMPL;
}

/* Blobs: the bytes follow the object. */

typedef struct {
	ID3DBlob iface;
	LONG refs;
	SIZE_T size;
	BYTE *data;
} blob;

static HRESULT STDMETHODCALLTYPE blob_query(ID3DBlob *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D10Blob) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		ID3D10Blob_AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE blob_add_ref(ID3DBlob *iface)
{
	return (ULONG)InterlockedIncrement(&((blob *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE blob_release(ID3DBlob *iface)
{
	const LONG refs = InterlockedDecrement(&((blob *)iface)->refs);
	if (!refs)
		FREE(iface);
	return (ULONG)refs;
}

static void *STDMETHODCALLTYPE blob_pointer(ID3DBlob *iface)
{
	return ((blob *)iface)->data;
}

static SIZE_T STDMETHODCALLTYPE blob_size(ID3DBlob *iface)
{
	return ((blob *)iface)->size;
}

static ID3D10BlobVtbl blob_vtbl = {blob_query, blob_add_ref, blob_release, blob_pointer, blob_size};

static blob *new_blob(SIZE_T size)
{
	blob *object = ALLOC(sizeof(blob) + size + 1);
	if (!object)
		return NULL;
	object->iface.lpVtbl = &blob_vtbl;
	object->refs = 1;
	object->size = size;
	object->data = (BYTE *)(object + 1);
	return object;
}

HRESULT blob_of(const void *data, SIZE_T size, ID3DBlob **out)
{
	blob *object = new_blob(size);
	*out = NULL;
	if (!object)
		return E_OUTOFMEMORY;
	if (size)
		memcpy(object->data, data, size);
	*out = &object->iface;
	return S_OK;
}

/* A text blob keeps its terminator inside the size, as the compiler's messages and listings do. */
HRESULT text_blob(const char *text, size_t length, ID3DBlob **out)
{
	blob *object = new_blob(length + 1);
	*out = NULL;
	if (!object)
		return E_OUTOFMEMORY;
	memcpy(object->data, text, length);
	object->data[length] = 0;
	*out = &object->iface;
	return S_OK;
}

EXPORT HRESULT WINAPI D3DCreateBlob(SIZE_T size, ID3DBlob **out)
{
	blob *object;
	if (!out)
		return E_INVALIDARG;
	object = new_blob(size);
	*out = object ? &object->iface : NULL;
	return object ? S_OK : E_OUTOFMEMORY;
}

/* Requests. */

void put(request *out, const void *bytes, size_t size)
{
	if (out->failed)
		return;
	if (out->size + size > out->capacity) {
		size_t capacity = out->capacity ? out->capacity : 256;
		BYTE *grown;
		while (capacity < out->size + size)
			capacity *= 2;
		grown = GROW(out->data, capacity);
		if (!grown) {
			out->failed = TRUE;
			return;
		}
		out->data = grown;
		out->capacity = capacity;
	}
	if (size)
		memcpy(out->data + out->size, bytes, size);
	out->size += size;
}

void put_word(request *out, UINT value)
{
	put(out, &value, 4);
}

void put_bytes(request *out, const void *bytes, size_t size)
{
	put_word(out, (UINT)size);
	put(out, bytes, size);
}

void put_text(request *out, const char *text)
{
	put_bytes(out, text ? text : "", text ? length_of(text) : 0);
}

/* Sends the request and frees it. Returns the answer's handle, or 0 when the runtime could not read it. */
UINT send(request *out, UINT *status, UINT *system)
{
	UINT words[2] = {INVALID, 0}, handle = 0;
	if (!out->failed && out->size <= 0xffffffffu)
		handle = RavenShaderRequest(out->data, (UINT)out->size);
	FREE(out->data);
	out->data = NULL;
	if (handle)
		RavenShaderResult(handle, PART_STATUS, words, sizeof(words));
	*status = words[0];
	if (system)
		*system = words[1];
	return handle;
}

/* One part of an answer as a blob; an empty part gives no blob. */
HRESULT answer_part(UINT handle, UINT part, BOOL text, ID3DBlob **out)
{
	const UINT size = RavenShaderResult(handle, part, NULL, 0);
	blob *object;
	*out = NULL;
	if (!size)
		return S_OK;
	object = new_blob(text ? size + 1 : size);
	if (!object)
		return E_OUTOFMEMORY;
	RavenShaderResult(handle, part, object->data, size);
	if (text)
		object->data[size] = 0;
	*out = &object->iface;
	return S_OK;
}

static BOOL is_container(const void *data, SIZE_T size)
{
	const BYTE *bytes = data;
	return data && size >= 32 && bytes[0] == 'D' && bytes[1] == 'X' && bytes[2] == 'B' && bytes[3] == 'C';
}

/* Compiling and preprocessing. */

typedef struct {
	char *name;
	BYTE *data;
	UINT size;
} include_file;

typedef struct {
	include_file *files;
	UINT count;
} include_set;

static void free_includes(include_set *set)
{
	UINT index;
	for (index = 0; index < set->count; ++index) {
		FREE(set->files[index].name);
		FREE(set->files[index].data);
	}
	FREE(set->files);
}

/* Reads an include from disk next to the file that started the compile, then from the current directory. */
static BOOL read_standard_include(const char *base, UINT codepage, const char *name, BYTE **data, UINT *size)
{
	char path[MAX_PATH * 3];
	WCHAR wide[MAX_PATH];
	size_t directory = 0, index, length = length_of(name);
	int attempt;
	if (base)
		for (index = 0; base[index]; ++index)
			if (base[index] == '\\' || base[index] == '/')
				directory = index + 1;
	for (attempt = 0; attempt < 2; ++attempt) {
		HANDLE file;
		DWORD high = 0, low, read = 0;
		const size_t prefix = attempt == 0 ? directory : 0;
		if (attempt == 1 && !directory)
			break;
		if (prefix + length >= sizeof(path))
			continue;
		memcpy(path, base, prefix);
		memcpy(path + prefix, name, length + 1);
		if (!MultiByteToWideChar(codepage, 0, path, -1, wide, MAX_PATH))
			continue;
		file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		if (file == INVALID_HANDLE_VALUE)
			continue;
		low = GetFileSize(file, &high);
		if (high || low == INVALID_FILE_SIZE || !(*data = ALLOC(low + 1))) {
			CloseHandle(file);
			return FALSE;
		}
		if (!ReadFile(file, *data, low, &read, NULL) || read != low) {
			FREE(*data);
			CloseHandle(file);
			return FALSE;
		}
		CloseHandle(file);
		*size = low;
		return TRUE;
	}
	return FALSE;
}

static BOOL open_include(ID3DInclude *include, const char *base, UINT codepage, const char *name, BOOL system, include_file *file)
{
	const void *data = NULL;
	UINT size = 0;
	size_t length = length_of(name);
	if (!(file->name = ALLOC(length + 1)))
		return FALSE;
	memcpy(file->name, name, length + 1);
	if (include == D3D_COMPILE_STANDARD_FILE_INCLUDE)
		return read_standard_include(base, codepage, name, &file->data, &file->size);
	if (FAILED(ID3DInclude_Open(include, system ? D3D_INCLUDE_SYSTEM : D3D_INCLUDE_LOCAL, name, NULL, &data, &size)))
		return FALSE;
	file->data = ALLOC(size + 1);
	if (file->data) {
		if (size)
			memcpy(file->data, data, size);
		file->size = size;
	}
	ID3DInclude_Close(include, data);
	return file->data != NULL;
}

static HRESULT include_failure(const char *source, const char *name, ID3DBlob **errors)
{
	char text[MAX_PATH * 2 + 96];
	size_t at = 0, length;
	const char *part[] = {source && *source ? source : "memory", "(1,1): error X1507: failed to open source file: '", name, "'\n"};
	int index;
	for (index = 0; index < 4; ++index)
		for (length = 0; part[index][length] && at < sizeof(text) - 1; ++length)
			text[at++] = part[index][length];
	if (errors)
		text_blob(text, at, errors);
	return E_FAIL;
}

static HRESULT run_compile(UINT mode, const void *data, SIZE_T size, const char *name, UINT codepage, const D3D_SHADER_MACRO *defines,
	ID3DInclude *include, const char *entry, const char *target, UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **errors)
{
	include_set files = {NULL, 0};
	HRESULT result = E_FAIL;
	if (code)
		*code = NULL;
	if (errors)
		*errors = NULL;
	if (!data || !code)
		return E_INVALIDARG;
	for (;;) {
		request out = {NULL, 0, 0, FALSE};
		const D3D_SHADER_MACRO *macro;
		UINT count = 0, index, status, system, handle;
		put_word(&out, mode);
		put_word(&out, flags);
		put_word(&out, effect_flags);
		put_bytes(&out, data, size);
		put_text(&out, name);
		put_text(&out, entry);
		put_text(&out, target);
		for (macro = defines; macro && macro->Name; ++macro)
			++count;
		put_word(&out, count);
		for (macro = defines; macro && macro->Name; ++macro) {
			put_text(&out, macro->Name);
			/* A macro without a value is defined as 1, as on the command line. */
			put_text(&out, macro->Definition ? macro->Definition : "1");
		}
		put_word(&out, files.count);
		for (index = 0; index < files.count; ++index) {
			put_text(&out, files.files[index].name);
			put_bytes(&out, files.files[index].data, files.files[index].size);
		}
		handle = send(&out, &status, &system);
		if (!handle) {
			result = out.failed ? E_OUTOFMEMORY : E_FAIL;
			break;
		}
		if (status == NEEDS_INCLUDE) {
			const UINT needed = RavenShaderResult(handle, PART_INCLUDE, NULL, 0);
			char *wanted = ALLOC(needed + 1);
			include_file *grown;
			BOOL opened = FALSE;
			if (wanted)
				RavenShaderResult(handle, PART_INCLUDE, wanted, needed);
			RavenShaderRelease(handle);
			grown = wanted && files.count < 256 ? GROW(files.files, (files.count + 1) * sizeof(include_file)) : NULL;
			if (grown) {
				files.files = grown;
				opened = include && open_include(include, name, codepage, wanted, system, &files.files[files.count]);
				++files.count;
			}
			if (!opened) {
				result = include_failure(name, wanted ? wanted : "", errors);
				FREE(wanted);
				break;
			}
			FREE(wanted);
			continue;
		}
		if (status == DONE || status == FAILED) {
			result = answer_part(handle, PART_CODE, mode == MODE_PREPROCESS, code);
			if (SUCCEEDED(result) && errors)
				result = answer_part(handle, PART_MESSAGES, TRUE, errors);
			if (SUCCEEDED(result) && status == FAILED)
				result = E_FAIL;
		}
		RavenShaderRelease(handle);
		break;
	}
	free_includes(&files);
	return result;
}

EXPORT HRESULT WINAPI D3DCompile2(const void *data, SIZE_T size, const char *name, const D3D_SHADER_MACRO *defines, ID3DInclude *include,
	const char *entry, const char *target, UINT flags, UINT effect_flags, UINT secondary_flags, const void *secondary, SIZE_T secondary_size,
	ID3DBlob **code, ID3DBlob **errors)
{
	const BOOL effect = target && target[0] == 'f' && target[1] == 'x' && target[2] == '_';
	if (code)
		*code = NULL;
	if (errors)
		*errors = NULL;
	if (!target || (!entry && !effect))
		return E_INVALIDARG;
	/* Secondary data would change what comes out; it is refused rather than ignored. */
	if (secondary_flags && secondary)
		return unimplemented("D3DCompile2 secondary data");
	return run_compile(MODE_COMPILE, data, size, name, CP_ACP, defines, include, entry ? entry : "", target, flags, effect_flags, code, errors);
}

EXPORT HRESULT WINAPI D3DCompile(const void *data, SIZE_T size, const char *name, const D3D_SHADER_MACRO *defines, ID3DInclude *include,
	const char *entry, const char *target, UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **errors)
{
	return D3DCompile2(data, size, name, defines, include, entry, target, flags, effect_flags, 0, NULL, 0, code, errors);
}

EXPORT HRESULT WINAPI D3DPreprocess(const void *data, SIZE_T size, const char *name, const D3D_SHADER_MACRO *defines, ID3DInclude *include,
	ID3DBlob **text, ID3DBlob **errors)
{
	return run_compile(MODE_PREPROCESS, data, size, name, CP_ACP, defines, include, "", "", 0, 0, text, errors);
}

static HRESULT read_whole_file(const WCHAR *path, BYTE **data, DWORD *size)
{
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	DWORD high = 0, read = 0;
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	*size = GetFileSize(file, &high);
	if (high || *size == INVALID_FILE_SIZE) {
		CloseHandle(file);
		return E_OUTOFMEMORY;
	}
	if (!(*data = ALLOC(*size + 1))) {
		CloseHandle(file);
		return E_OUTOFMEMORY;
	}
	if (!ReadFile(file, *data, *size, &read, NULL) || read != *size) {
		const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
		FREE(*data);
		CloseHandle(file);
		return FAILED(error) ? error : E_FAIL;
	}
	CloseHandle(file);
	return S_OK;
}

EXPORT HRESULT WINAPI D3DCompileFromFile(const WCHAR *path, const D3D_SHADER_MACRO *defines, ID3DInclude *include, const char *entry,
	const char *target, UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **errors)
{
	char name[MAX_PATH * 3];
	BYTE *data;
	DWORD size;
	HRESULT result;
	if (code)
		*code = NULL;
	if (errors)
		*errors = NULL;
	if (!path || !target || (!entry && !(target[0] == 'f' && target[1] == 'x' && target[2] == '_')))
		return E_INVALIDARG;
	if (FAILED(result = read_whole_file(path, &data, &size)))
		return result;
	/* Messages and standard includes use the path as given, in UTF-8. */
	if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, name, sizeof(name), NULL, NULL))
		name[0] = 0;
	result = run_compile(MODE_COMPILE, data, size, name, CP_UTF8, defines, include, entry ? entry : "", target, flags, effect_flags, code, errors);
	FREE(data);
	return result;
}

/* Container parts. */

static BOOL is_legacy_program(const void *data, SIZE_T size)
{
	const BYTE *bytes = data;
	return data && size >= 8 && !(size & 3) && (bytes[3] == 0xff && (bytes[2] == 0xff || bytes[2] == 0xfe)) && bytes[1] >= 1 && bytes[1] <= 3;
}

/* What the answers about a container are called: only a refusal has a name of its own. */
static HRESULT container_status(UINT status)
{
	return status == DONE ? S_OK : status == REFUSED ? D3DERR_INVALIDCALL : E_FAIL;
}

/* Leaves `out` alone unless there is something to put in it. */
static HRESULT container_request(UINT mode, const void *data, SIZE_T size, UINT word, const void *extra, SIZE_T extra_size, BOOL text,
	ID3DBlob **out)
{
	request in = {NULL, 0, 0, FALSE};
	ID3DBlob *made = NULL;
	UINT status, handle;
	HRESULT result;
	put_word(&in, mode);
	put_bytes(&in, data, size);
	put_word(&in, word);
	if (mode == MODE_SET_PART)
		put_bytes(&in, extra, extra_size);
	if (!(handle = send(&in, &status, NULL)))
		return in.failed ? E_OUTOFMEMORY : E_FAIL;
	result = container_status(status);
	if (SUCCEEDED(result) && out)
		result = answer_part(handle, PART_CODE, text, &made);
	RavenShaderRelease(handle);
	if (SUCCEEDED(result) && out) {
		if (!made)
			return E_FAIL;
		*out = made;
	}
	return result;
}

EXPORT HRESULT WINAPI D3DGetBlobPart(const void *data, SIZE_T size, D3D_BLOB_PART part, UINT flags, ID3DBlob **out)
{
	if (flags || !out || !is_container(data, size))
		return D3DERR_INVALIDCALL;
	return container_request(MODE_PART, data, size, (UINT)part, NULL, 0, FALSE, out);
}

EXPORT HRESULT WINAPI D3DGetInputSignatureBlob(const void *data, SIZE_T size, ID3DBlob **out)
{
	return D3DGetBlobPart(data, size, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, out);
}

EXPORT HRESULT WINAPI D3DGetOutputSignatureBlob(const void *data, SIZE_T size, ID3DBlob **out)
{
	return D3DGetBlobPart(data, size, D3D_BLOB_OUTPUT_SIGNATURE_BLOB, 0, out);
}

EXPORT HRESULT WINAPI D3DGetInputAndOutputSignatureBlob(const void *data, SIZE_T size, ID3DBlob **out)
{
	return D3DGetBlobPart(data, size, D3D_BLOB_INPUT_AND_OUTPUT_SIGNATURE_BLOB, 0, out);
}

EXPORT HRESULT WINAPI D3DGetDebugInfo(const void *data, SIZE_T size, ID3DBlob **out)
{
	return D3DGetBlobPart(data, size, D3D_BLOB_DEBUG_INFO, 0, out);
}

EXPORT HRESULT WINAPI D3DStripShader(const void *data, SIZE_T size, UINT flags, ID3DBlob **out)
{
	if (!out)
		return E_FAIL;
	if (!is_container(data, size))
		return D3DERR_INVALIDCALL;
	return container_request(MODE_STRIP, data, size, flags, NULL, 0, FALSE, out);
}

EXPORT HRESULT WINAPI D3DSetBlobPart(const void *data, SIZE_T size, D3D_BLOB_PART part, UINT flags, const void *part_data, SIZE_T part_size,
	ID3DBlob **out)
{
	if (flags || !out || !part_data || !part_size || !is_container(data, size))
		return D3DERR_INVALIDCALL;
	return container_request(MODE_SET_PART, data, size, (UINT)part, part_data, part_size, FALSE, out);
}

EXPORT HRESULT WINAPI D3DDisassemble(const void *data, SIZE_T size, UINT flags, const char *comments, ID3DBlob **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	/* Shader model 1 to 3 programs are bare tokens, which only a listing is asked of. */
	if (!is_container(data, size) && !is_legacy_program(data, size))
		return E_FAIL;
	return container_request(MODE_DISASSEMBLE, data, size, flags, NULL, 0, TRUE, out);
}

EXPORT HRESULT WINAPI D3DReadFileToBlob(const WCHAR *path, ID3DBlob **out)
{
	BYTE *data;
	DWORD size;
	HRESULT result;
	if (!path || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(result = read_whole_file(path, &data, &size)))
		return result;
	result = blob_of(data, size, out);
	FREE(data);
	return result;
}

EXPORT HRESULT WINAPI D3DWriteBlobToFile(ID3DBlob *source, const WCHAR *path, BOOL overwrite)
{
	HANDLE file;
	DWORD written = 0, size;
	BOOL wrote;
	if (!source || !path)
		return E_INVALIDARG;
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, overwrite ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	size = (DWORD)ID3D10Blob_GetBufferSize(source);
	wrote = WriteFile(file, ID3D10Blob_GetBufferPointer(source), size, &written, NULL) && written == size;
	CloseHandle(file);
	return wrote ? S_OK : E_FAIL;
}

/* Reflection: everything is read once, when the reflector is made, from a copy of the container it keeps. */

/* The interface began in Direct3D 10 and grew at its end, as did the descriptions it fills: each caller gets no more than its own knows. */
typedef enum { SHAPE_10, SHAPE_42, SHAPE_43, SHAPE_47 } reflection_shape;

typedef struct reflected_type {
	ID3D11ShaderReflectionType iface;
	D3D11_SHADER_TYPE_DESC desc;
	struct reflected_type **members;
	const char **member_names;
	/* The class below, that of which an array is made or which an interface is, and the interfaces a class has. */
	struct reflected_type *base, *sub, **interfaces;
	UINT interface_count, offset, told;
	struct reflected_type *next;
} reflected_type;

typedef struct reflected_buffer reflected_buffer;

typedef struct {
	ID3D11ShaderReflectionVariable iface;
	D3D11_SHADER_VARIABLE_DESC desc;
	reflected_type *type;
	reflected_buffer *buffer;
	/* The slots of an interface, or none, and how much of the description is told. */
	UINT slot, slots, told;
} reflected_variable;

struct reflected_buffer {
	ID3D11ShaderReflectionConstantBuffer iface;
	D3D11_SHADER_BUFFER_DESC desc;
	reflected_variable *variables;
};

typedef struct {
	D3D11_SIGNATURE_PARAMETER_DESC *elements;
	UINT count;
} reflected_signature;

typedef struct {
	ID3D11ShaderReflection iface;
	LONG refs;
	BYTE *data;
	SIZE_T size;
	D3D11_SHADER_DESC desc;
	reflected_buffer *buffers;
	D3D11_SHADER_INPUT_BIND_DESC *bindings;
	reflected_signature inputs, outputs, patch;
	reflected_type *types;
	UINT group[3], movs, movcs, conversions, bitwise, sample_frequency, interface_slots;
	UINT64 needs;
	D3D_FEATURE_LEVEL level;
	reflection_shape shape;
} reflection;

/* The description of a parameter: Direct3D 10 knows no streams and only the last interface minimum precisions. */
static HRESULT signature_answer(const reflection *object, const reflected_signature *signature, UINT index, D3D11_SIGNATURE_PARAMETER_DESC *desc)
{
	if (!desc || index >= signature->count)
		return E_INVALIDARG;
	memcpy(desc, &signature->elements[index], object->shape == SHAPE_10 ? offsetof(D3D11_SIGNATURE_PARAMETER_DESC, Stream) :
		object->shape < SHAPE_47 ? offsetof(D3D11_SIGNATURE_PARAMETER_DESC, MinPrecision) : sizeof *desc);
	return S_OK;
}

/* What a lookup that finds nothing returns: objects whose GetDesc fails. */
static reflected_type null_type;
static reflected_variable null_variable;
static reflected_buffer null_buffer;

static HRESULT STDMETHODCALLTYPE type_desc(ID3D11ShaderReflectionType *iface, D3D11_SHADER_TYPE_DESC *desc)
{
	const reflected_type *type = (reflected_type *)iface;
	if (type == &null_type || !desc)
		return E_FAIL;
	memcpy(desc, &type->desc, type->told);
	return S_OK;
}

static ID3D11ShaderReflectionType *STDMETHODCALLTYPE type_member(ID3D11ShaderReflectionType *iface, UINT index)
{
	const reflected_type *type = (reflected_type *)iface;
	if (type == &null_type || index >= type->desc.Members)
		return &null_type.iface;
	return &type->members[index]->iface;
}

static ID3D11ShaderReflectionType *STDMETHODCALLTYPE type_member_named(ID3D11ShaderReflectionType *iface, const char *name)
{
	const reflected_type *type = (reflected_type *)iface;
	UINT index;
	if (type == &null_type || !name)
		return &null_type.iface;
	for (index = 0; index < type->desc.Members; ++index)
		if (type->member_names[index] && same_text(type->member_names[index], name))
			return &type->members[index]->iface;
	return &null_type.iface;
}

static const char *STDMETHODCALLTYPE type_member_name(ID3D11ShaderReflectionType *iface, UINT index)
{
	const reflected_type *type = (reflected_type *)iface;
	if (type == &null_type)
		return "$Invalid";
	return index < type->desc.Members ? type->member_names[index] : NULL;
}

static BOOL types_equal(const reflected_type *a, const reflected_type *b)
{
	UINT index;
	if (a == b)
		return TRUE;
	if (a->desc.Class != b->desc.Class || a->desc.Type != b->desc.Type || a->desc.Rows != b->desc.Rows || a->desc.Columns != b->desc.Columns ||
		a->desc.Elements != b->desc.Elements || a->desc.Members != b->desc.Members)
		return FALSE;
	if ((a->desc.Name == NULL) != (b->desc.Name == NULL) || (a->desc.Name && !same_text(a->desc.Name, b->desc.Name)))
		return FALSE;
	for (index = 0; index < a->desc.Members; ++index)
		if (!types_equal(a->members[index], b->members[index]) || a->members[index]->desc.Offset != b->members[index]->desc.Offset)
			return FALSE;
	return TRUE;
}

static HRESULT STDMETHODCALLTYPE type_equal(ID3D11ShaderReflectionType *iface, ID3D11ShaderReflectionType *other)
{
	if ((reflected_type *)iface == &null_type)
		return E_FAIL;
	if ((reflected_type *)other == &null_type)
		return S_FALSE;
	return types_equal((reflected_type *)iface, (reflected_type *)other) ? S_OK : S_FALSE;
}

static ID3D11ShaderReflectionType *STDMETHODCALLTYPE type_sub(ID3D11ShaderReflectionType *iface)
{
	reflected_type *const type = (reflected_type *)iface;
	return type == &null_type ? iface : type->sub ? &type->sub->iface : NULL;
}

static ID3D11ShaderReflectionType *STDMETHODCALLTYPE type_base(ID3D11ShaderReflectionType *iface)
{
	reflected_type *const type = (reflected_type *)iface;
	return type == &null_type ? iface : type->base ? &type->base->iface : NULL;
}

static UINT STDMETHODCALLTYPE type_interface_count(ID3D11ShaderReflectionType *iface)
{
	return ((reflected_type *)iface)->interface_count;
}

static ID3D11ShaderReflectionType *STDMETHODCALLTYPE type_interface(ID3D11ShaderReflectionType *iface, UINT index)
{
	reflected_type *const type = (reflected_type *)iface;
	return index < type->interface_count ? &type->interfaces[index]->iface : &null_type.iface;
}

static HRESULT STDMETHODCALLTYPE type_is_of(ID3D11ShaderReflectionType *iface, ID3D11ShaderReflectionType *other)
{
	const reflected_type *type = (reflected_type *)iface;
	if (type == &null_type)
		return E_FAIL;
	if ((reflected_type *)other == &null_type)
		return S_FALSE;
	for (; type; type = type->base)
		if (types_equal(type, (reflected_type *)other))
			return S_OK;
	return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE type_implements(ID3D11ShaderReflectionType *iface, ID3D11ShaderReflectionType *base)
{
	const reflected_type *type = (reflected_type *)iface;
	UINT index;
	if (type == &null_type)
		return E_FAIL;
	if ((reflected_type *)base == &null_type)
		return S_FALSE;
	for (; type; type = type->base)
		for (index = 0; index < type->interface_count; ++index)
			if (types_equal(type->interfaces[index], (reflected_type *)base))
				return S_OK;
	return S_FALSE;
}

static ID3D11ShaderReflectionTypeVtbl type_vtbl = {type_desc, type_member, type_member_named, type_member_name, type_equal, type_sub,
	type_base, type_interface_count, type_interface, type_is_of, type_implements};

static HRESULT STDMETHODCALLTYPE variable_desc(ID3D11ShaderReflectionVariable *iface, D3D11_SHADER_VARIABLE_DESC *desc)
{
	const reflected_variable *variable = (reflected_variable *)iface;
	if (variable == &null_variable || !desc)
		return E_FAIL;
	memcpy(desc, &variable->desc, variable->told);
	return S_OK;
}

static ID3D11ShaderReflectionType *STDMETHODCALLTYPE variable_type(ID3D11ShaderReflectionVariable *iface)
{
	const reflected_variable *variable = (reflected_variable *)iface;
	return variable == &null_variable ? &null_type.iface : &variable->type->iface;
}

static ID3D11ShaderReflectionConstantBuffer *STDMETHODCALLTYPE variable_buffer(ID3D11ShaderReflectionVariable *iface)
{
	const reflected_variable *variable = (reflected_variable *)iface;
	return variable == &null_variable ? &null_buffer.iface : &variable->buffer->iface;
}

static UINT STDMETHODCALLTYPE variable_slot(ID3D11ShaderReflectionVariable *iface, UINT index)
{
	const reflected_variable *variable = (reflected_variable *)iface;
	return index < variable->slots ? variable->slot + index : ~0u;
}

static ID3D11ShaderReflectionVariableVtbl variable_vtbl = {variable_desc, variable_type, variable_buffer, variable_slot};

static HRESULT STDMETHODCALLTYPE buffer_desc(ID3D11ShaderReflectionConstantBuffer *iface, D3D11_SHADER_BUFFER_DESC *desc)
{
	const reflected_buffer *buffer = (reflected_buffer *)iface;
	if (buffer == &null_buffer || !desc)
		return E_FAIL;
	*desc = buffer->desc;
	return S_OK;
}

static ID3D11ShaderReflectionVariable *STDMETHODCALLTYPE buffer_variable(ID3D11ShaderReflectionConstantBuffer *iface, UINT index)
{
	const reflected_buffer *buffer = (reflected_buffer *)iface;
	if (buffer == &null_buffer || index >= buffer->desc.Variables)
		return &null_variable.iface;
	return &buffer->variables[index].iface;
}

static ID3D11ShaderReflectionVariable *STDMETHODCALLTYPE buffer_variable_named(ID3D11ShaderReflectionConstantBuffer *iface, const char *name)
{
	const reflected_buffer *buffer = (reflected_buffer *)iface;
	UINT index;
	if (buffer == &null_buffer || !name)
		return &null_variable.iface;
	for (index = 0; index < buffer->desc.Variables; ++index)
		if (buffer->variables[index].desc.Name && same_text(buffer->variables[index].desc.Name, name))
			return &buffer->variables[index].iface;
	return &null_variable.iface;
}

static ID3D11ShaderReflectionConstantBufferVtbl buffer_vtbl = {buffer_desc, buffer_variable, buffer_variable_named};

static ULONG STDMETHODCALLTYPE reflection_add_ref(ID3D11ShaderReflection *iface);

/* The interface each shape is known by. */
static const GUID reflection_faces[] = {
	[SHAPE_10] = {0xd40e20b6, 0xf8f7, 0x42ad, {0xab, 0x20, 0x4b, 0xaf, 0x8f, 0x15, 0xdf, 0xaa}},
	[SHAPE_42] = {0x17f27486, 0xa342, 0x4d10, {0x88, 0x42, 0xab, 0x08, 0x74, 0xe7, 0xf6, 0x70}},
	[SHAPE_43] = {0x0a233719, 0x3960, 0x4578, {0x9d, 0x7c, 0x20, 0x3b, 0x8b, 0x1d, 0x9c, 0xc1}},
	[SHAPE_47] = {0x8d536ca1, 0x0cca, 0x4956, {0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84}}};

static HRESULT STDMETHODCALLTYPE reflection_query(ID3D11ShaderReflection *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &reflection_faces[((reflection *)iface)->shape]) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		reflection_add_ref(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE reflection_add_ref(ID3D11ShaderReflection *iface)
{
	return (ULONG)InterlockedIncrement(&((reflection *)iface)->refs);
}

static void free_reflection(reflection *object)
{
	UINT index;
	while (object->types) {
		reflected_type *next = object->types->next;
		FREE(object->types->members);
		FREE(object->types->interfaces);
		FREE(object->types->member_names);
		FREE(object->types);
		object->types = next;
	}
	if (object->buffers)
		for (index = 0; index < object->desc.ConstantBuffers; ++index)
			FREE(object->buffers[index].variables);
	FREE(object->buffers);
	FREE(object->bindings);
	FREE(object->inputs.elements);
	FREE(object->outputs.elements);
	FREE(object->patch.elements);
	FREE(object->data);
	FREE(object);
}

static ULONG STDMETHODCALLTYPE reflection_release(ID3D11ShaderReflection *iface)
{
	const LONG refs = InterlockedDecrement(&((reflection *)iface)->refs);
	if (!refs)
		free_reflection((reflection *)iface);
	return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE reflection_desc(ID3D11ShaderReflection *iface, D3D11_SHADER_DESC *desc)
{
	if (!desc)
		return E_FAIL;
	memcpy(desc, &((reflection *)iface)->desc, ((reflection *)iface)->shape == SHAPE_10 ? offsetof(D3D11_SHADER_DESC, InputPrimitive) : sizeof *desc);
	return S_OK;
}

static ID3D11ShaderReflectionConstantBuffer *STDMETHODCALLTYPE reflection_buffer(ID3D11ShaderReflection *iface, UINT index)
{
	reflection *object = (reflection *)iface;
	return index < object->desc.ConstantBuffers ? &object->buffers[index].iface : &null_buffer.iface;
}

static ID3D11ShaderReflectionConstantBuffer *STDMETHODCALLTYPE reflection_buffer_named(ID3D11ShaderReflection *iface, const char *name)
{
	reflection *object = (reflection *)iface;
	UINT index;
	for (index = 0; name && index < object->desc.ConstantBuffers; ++index)
		if (object->buffers[index].desc.Name && same_text(object->buffers[index].desc.Name, name))
			return &object->buffers[index].iface;
	return &null_buffer.iface;
}

static HRESULT STDMETHODCALLTYPE reflection_binding(ID3D11ShaderReflection *iface, UINT index, D3D11_SHADER_INPUT_BIND_DESC *desc)
{
	reflection *object = (reflection *)iface;
	if (!desc || index >= object->desc.BoundResources)
		return E_INVALIDARG;
	*desc = object->bindings[index];
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE reflection_input(ID3D11ShaderReflection *iface, UINT index, D3D11_SIGNATURE_PARAMETER_DESC *desc)
{
	return signature_answer((reflection *)iface, &((reflection *)iface)->inputs, index, desc);
}

static HRESULT STDMETHODCALLTYPE reflection_output(ID3D11ShaderReflection *iface, UINT index, D3D11_SIGNATURE_PARAMETER_DESC *desc)
{
	return signature_answer((reflection *)iface, &((reflection *)iface)->outputs, index, desc);
}

static HRESULT STDMETHODCALLTYPE reflection_patch(ID3D11ShaderReflection *iface, UINT index, D3D11_SIGNATURE_PARAMETER_DESC *desc)
{
	return signature_answer((reflection *)iface, &((reflection *)iface)->patch, index, desc);
}

static ID3D11ShaderReflectionVariable *STDMETHODCALLTYPE reflection_variable_named(ID3D11ShaderReflection *iface, const char *name)
{
	reflection *object = (reflection *)iface;
	UINT index;
	for (index = 0; name && index < object->desc.ConstantBuffers; ++index) {
		ID3D11ShaderReflectionVariable *found = buffer_variable_named(&object->buffers[index].iface, name);
		if (found != &null_variable.iface)
			return found;
	}
	return &null_variable.iface;
}

static HRESULT STDMETHODCALLTYPE reflection_binding_named(ID3D11ShaderReflection *iface, const char *name, D3D11_SHADER_INPUT_BIND_DESC *desc)
{
	reflection *object = (reflection *)iface;
	UINT index;
	if (!name || !desc)
		return E_INVALIDARG;
	for (index = 0; index < object->desc.BoundResources; ++index)
		if (object->bindings[index].Name && same_text(object->bindings[index].Name, name)) {
			*desc = object->bindings[index];
			return S_OK;
		}
	return E_INVALIDARG;
}

static UINT STDMETHODCALLTYPE reflection_movs(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->movs;
}

static UINT STDMETHODCALLTYPE reflection_movcs(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->movcs;
}

static UINT STDMETHODCALLTYPE reflection_conversions(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->conversions;
}

static UINT STDMETHODCALLTYPE reflection_bitwise(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->bitwise;
}

static D3D_PRIMITIVE STDMETHODCALLTYPE reflection_gs_input(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->desc.InputPrimitive;
}

static BOOL STDMETHODCALLTYPE reflection_sample_frequency(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->sample_frequency;
}

static UINT STDMETHODCALLTYPE reflection_interface_slots(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->interface_slots;
}

static HRESULT STDMETHODCALLTYPE reflection_feature_level(ID3D11ShaderReflection *iface, D3D_FEATURE_LEVEL *level)
{
	if (!level)
		return E_INVALIDARG;
	*level = ((reflection *)iface)->level;
	return S_OK;
}

static UINT STDMETHODCALLTYPE reflection_group(ID3D11ShaderReflection *iface, UINT *x, UINT *y, UINT *z)
{
	const reflection *object = (reflection *)iface;
	if (x)
		*x = object->group[0];
	if (y)
		*y = object->group[1];
	if (z)
		*z = object->group[2];
	return object->group[0] * object->group[1] * object->group[2];
}

static UINT64 STDMETHODCALLTYPE reflection_requires(ID3D11ShaderReflection *iface)
{
	return ((reflection *)iface)->needs;
}

static ID3D11ShaderReflectionVtbl reflection_vtbl = {reflection_query, reflection_add_ref, reflection_release, reflection_desc,
	reflection_buffer, reflection_buffer_named, reflection_binding, reflection_input, reflection_output, reflection_patch,
	reflection_variable_named, reflection_binding_named, reflection_movs, reflection_movcs, reflection_conversions, reflection_bitwise,
	reflection_gs_input, reflection_sample_frequency, reflection_interface_slots, reflection_feature_level, reflection_group,
	reflection_requires};

/* A chunk of the kept container. */
typedef struct {
	const BYTE *data;
	UINT size;
} chunk;

static UINT word_at(const chunk *part, UINT offset)
{
	UINT value = 0;
	if (offset <= part->size && part->size - offset >= 4)
		memcpy(&value, part->data + offset, 4);
	return value;
}

/* A string at an offset in the chunk, or NULL when it does not end inside it. */
static const char *string_at(const chunk *part, UINT offset)
{
	UINT end;
	if (!offset || offset >= part->size)
		return NULL;
	for (end = offset; end < part->size; ++end)
		if (!part->data[end])
			return (const char *)part->data + offset;
	return NULL;
}

static BOOL find_chunk(const reflection *object, const char *tag, chunk *out)
{
	const chunk all = {object->data, (UINT)object->size};
	const UINT count = word_at(&all, 28);
	UINT index;
	for (index = 0; index < count && index < 64; ++index) {
		const UINT offset = word_at(&all, 32 + index * 4);
		if (offset > all.size - 8 || memcmp(all.data + offset, tag, 4))
			continue;
		out->data = all.data + offset + 8;
		out->size = word_at(&all, offset + 4);
		if (out->size > all.size - offset - 8)
			return FALSE;
		return TRUE;
	}
	return FALSE;
}

static reflected_type *read_type(reflection *object, const chunk *part, UINT offset, BOOL sm5, UINT member_offset, UINT depth)
{
	reflected_type *type = ALLOC(sizeof(reflected_type));
	UINT members, index, at;
	if (!type)
		return NULL;
	type->iface.lpVtbl = &type_vtbl;
	type->next = object->types;
	object->types = type;
	type->desc.Class = (D3D_SHADER_VARIABLE_CLASS)(word_at(part, offset) & 0xffff);
	type->desc.Type = (D3D_SHADER_VARIABLE_TYPE)(word_at(part, offset) >> 16);
	type->desc.Rows = word_at(part, offset + 4) & 0xffff;
	type->desc.Columns = word_at(part, offset + 4) >> 16;
	type->desc.Elements = word_at(part, offset + 8) & 0xffff;
	members = word_at(part, offset + 8) >> 16;
	type->desc.Offset = member_offset;
	type->offset = offset;
	type->told = object->shape == SHAPE_10 ? offsetof(D3D11_SHADER_TYPE_DESC, Offset) + sizeof(UINT) : sizeof type->desc;
	if (sm5 && depth <= 32) {
		const UINT under = word_at(part, offset + 16), base = word_at(part, offset + 20), list = word_at(part, offset + 28);
		UINT count = word_at(part, offset + 24);
		type->desc.Name = string_at(part, word_at(part, offset + 32));
		if ((under && !(type->sub = read_type(object, part, under, sm5, 0, depth + 1))) ||
			(base && !(type->base = read_type(object, part, base, sm5, 0, depth + 1))))
			return NULL;
		if (!list || list > part->size || count > (part->size - list) / 4)
			count = 0;
		if (count && !(type->interfaces = ALLOC(count * sizeof(reflected_type *))))
			return NULL;
		for (; type->interface_count < count; ++type->interface_count)
			if (!(type->interfaces[type->interface_count] = read_type(object, part, word_at(part, list + type->interface_count * 4), sm5, 0, depth + 1)))
				return NULL;
	}
	at = word_at(part, offset + 12);
	if (!members || depth > 32 || !at)
		return type;
	type->members = ALLOC(members * sizeof(reflected_type *));
	type->member_names = ALLOC(members * sizeof(const char *));
	if (!type->members || !type->member_names)
		return NULL;
	for (index = 0; index < members; ++index) {
		const UINT entry = at + index * 12;
		type->member_names[index] = string_at(part, word_at(part, entry));
		if (!(type->members[index] = read_type(object, part, word_at(part, entry + 4), sm5, word_at(part, entry + 8), depth + 1)))
			return NULL;
	}
	type->desc.Members = members;
	return type;
}

static BOOL read_definitions(reflection *object)
{
	chunk part;
	UINT index, k, binding_size;
	BOOL sm5;
	if (!find_chunk(object, "RDEF", &part))
		return TRUE;
	/* "RD11", or the tag of shader model 5.1, whose bindings also carry their space and range. */
	sm5 = word_at(&part, 28) == 0x31314452 || word_at(&part, 28) == 0x25441313;
	binding_size = word_at(&part, 28) == 0x25441313 ? 40 : 32;
	object->interface_slots = sm5 ? word_at(&part, 56) : 0;
	object->desc.Creator = string_at(&part, word_at(&part, 24));
	object->desc.Flags = word_at(&part, 20);
	object->desc.ConstantBuffers = word_at(&part, 0);
	object->desc.BoundResources = word_at(&part, 8);
	if (object->desc.ConstantBuffers > 0x10000 || object->desc.BoundResources > 0x10000)
		return FALSE;
	if (object->desc.BoundResources && !(object->bindings = ALLOC(object->desc.BoundResources * sizeof(D3D11_SHADER_INPUT_BIND_DESC))))
		return FALSE;
	for (index = 0; index < object->desc.BoundResources; ++index) {
		const UINT at = word_at(&part, 12) + index * binding_size;
		D3D11_SHADER_INPUT_BIND_DESC *binding = &object->bindings[index];
		binding->Name = string_at(&part, word_at(&part, at));
		binding->Type = (D3D_SHADER_INPUT_TYPE)word_at(&part, at + 4);
		binding->ReturnType = (D3D_RESOURCE_RETURN_TYPE)word_at(&part, at + 8);
		binding->Dimension = (D3D_SRV_DIMENSION)word_at(&part, at + 12);
		binding->NumSamples = word_at(&part, at + 16);
		binding->BindPoint = word_at(&part, at + 20);
		binding->BindCount = word_at(&part, at + 24);
		/* How many components a texture gives is news of Direct3D 11. */
		binding->uFlags = word_at(&part, at + 28) & (object->shape == SHAPE_10 ? D3D_SIF_USERPACKED | D3D_SIF_COMPARISON_SAMPLER : ~0u);
	}
	if (object->desc.ConstantBuffers && !(object->buffers = ALLOC(object->desc.ConstantBuffers * sizeof(reflected_buffer))))
		return FALSE;
	for (index = 0; index < object->desc.ConstantBuffers; ++index) {
		const UINT at = word_at(&part, 4) + index * 24, variable_size = sm5 ? 40 : 24;
		reflected_buffer *buffer = &object->buffers[index];
		UINT variables_at;
		buffer->iface.lpVtbl = &buffer_vtbl;
		buffer->desc.Name = string_at(&part, word_at(&part, at));
		buffer->desc.Variables = word_at(&part, at + 4);
		variables_at = word_at(&part, at + 8);
		buffer->desc.Size = word_at(&part, at + 12);
		buffer->desc.uFlags = word_at(&part, at + 16);
		buffer->desc.Type = (D3D_CBUFFER_TYPE)word_at(&part, at + 20);
		if (buffer->desc.Variables > 0x10000)
			return FALSE;
		if (buffer->desc.Variables && !(buffer->variables = ALLOC(buffer->desc.Variables * sizeof(reflected_variable))))
			return FALSE;
		for (k = 0; k < buffer->desc.Variables; ++k) {
			const UINT entry = variables_at + k * variable_size, defaults = word_at(&part, entry + 20);
			reflected_variable *variable = &buffer->variables[k];
			variable->iface.lpVtbl = &variable_vtbl;
			variable->buffer = buffer;
			variable->told = object->shape == SHAPE_10 ? offsetof(D3D11_SHADER_VARIABLE_DESC, StartTexture) : sizeof variable->desc;
			variable->desc.Name = string_at(&part, word_at(&part, entry));
			variable->desc.StartOffset = word_at(&part, entry + 4);
			variable->desc.Size = word_at(&part, entry + 8);
			variable->desc.uFlags = word_at(&part, entry + 12);
			if (defaults && defaults < part.size && part.size - defaults >= variable->desc.Size)
				variable->desc.DefaultValue = (void *)(part.data + defaults);
			variable->desc.StartTexture = sm5 ? word_at(&part, entry + 24) : ~0u;
			variable->desc.TextureSize = sm5 ? word_at(&part, entry + 28) : 0;
			variable->desc.StartSampler = sm5 ? word_at(&part, entry + 32) : ~0u;
			variable->desc.SamplerSize = sm5 ? word_at(&part, entry + 36) : 0;
			/* A buffer of interfaces counts its places in slots. */
			if (buffer->desc.Type == D3D_CT_INTERFACE_POINTERS) {
				variable->slot = variable->desc.StartOffset;
				variable->slots = variable->desc.Size;
			}
			if (!(variable->type = read_type(object, &part, word_at(&part, entry + 16), sm5, 0, 0)))
				return FALSE;
		}
	}
	return TRUE;
}

/* What a pixel shader puts out carries no value in its container; the name tells it. */
static D3D_NAME pixel_output(const char *name)
{
	static const struct {
		const char *name;
		D3D_NAME value;
	} known[] = {{"SV_Target", D3D_NAME_TARGET}, {"SV_Depth", D3D_NAME_DEPTH}, {"SV_Coverage", D3D_NAME_COVERAGE},
		{"SV_DepthGreaterEqual", D3D_NAME_DEPTH_GREATER_EQUAL}, {"SV_DepthLessEqual", D3D_NAME_DEPTH_LESS_EQUAL}, {"SV_StencilRef", D3D_NAME_STENCIL_REF}};
	UINT index;
	for (index = 0; name && index < ARRAYSIZE(known); ++index)
		if (!lstrcmpiA(name, known[index].name))
			return known[index].value;
	return D3D_NAME_UNDEFINED;
}

/* Signatures: ISGN, OSGN and PCSG have 24 byte elements, OSG5 adds the stream in front, the "1" forms add a minimum precision after. */
static BOOL read_signature(reflection *object, const char *const *tags, reflected_signature *out)
{
	chunk part;
	UINT index, size = 0, count;
	BOOL streams = FALSE, precision = FALSE;
	for (; *tags; ++tags)
		if (find_chunk(object, *tags, &part)) {
			streams = (*tags)[3] == '5' || (*tags)[3] == '1';
			precision = (*tags)[3] == '1';
			size = precision ? 32 : streams ? 28 : 24;
			break;
		}
	if (!size)
		return TRUE;
	count = word_at(&part, 0);
	if (count > 0x1000)
		return FALSE;
	if (count && !(out->elements = ALLOC(count * sizeof(D3D11_SIGNATURE_PARAMETER_DESC))))
		return FALSE;
	out->count = count;
	for (index = 0; index < count; ++index) {
		UINT at = word_at(&part, 4) + index * size;
		D3D11_SIGNATURE_PARAMETER_DESC *element = &out->elements[index];
		if (streams) {
			element->Stream = word_at(&part, at);
			at += 4;
		}
		element->SemanticName = string_at(&part, word_at(&part, at));
		element->SemanticIndex = word_at(&part, at + 4);
		element->SystemValueType = (D3D_NAME)word_at(&part, at + 8);
		if (out == &object->outputs && !element->SystemValueType && !(object->desc.Version >> 16) && object->shape != SHAPE_10)
			element->SystemValueType = pixel_output(element->SemanticName);
		element->ComponentType = (D3D_REGISTER_COMPONENT_TYPE)word_at(&part, at + 12);
		element->Register = word_at(&part, at + 16);
		element->Mask = (BYTE)word_at(&part, at + 20);
		element->ReadWriteMask = (BYTE)(word_at(&part, at + 20) >> 8);
		if (precision)
			element->MinPrecision = (D3D_MIN_PRECISION)word_at(&part, at + 24);
	}
	return TRUE;
}

/* What the program itself tells: its version, the size of a thread group, and what a device must be able to do for it. */
static BOOL read_program(reflection *object)
{
	enum { customdata = 53, dcl_global_flags = 106, dcl_thread_group = 155 };
	chunk part, older, needs;
	UINT at, count, index, major;
	if (!find_chunk(object, "SHEX", &part) && !find_chunk(object, "SHDR", &part))
		return FALSE;
	object->desc.Version = word_at(&part, 0);
	major = object->desc.Version >> 4 & 15;
	object->level = major >= 5 ? D3D_FEATURE_LEVEL_11_0 : object->desc.Version & 15 ? D3D_FEATURE_LEVEL_10_1 : D3D_FEATURE_LEVEL_10_0;
	/* Beside a program for level 9 stands one of shader model 2, whose extended form is that of level 9.3. */
	if (find_chunk(object, "Aon9", &older))
		object->level = word_at(&older, word_at(&older, 12)) & 0xff ? D3D_FEATURE_LEVEL_9_3 : D3D_FEATURE_LEVEL_9_1;
	/* The bits are those of D3D_SHADER_REQUIRES_*. */
	if (find_chunk(object, "SFI0", &needs))
		object->needs = word_at(&needs, 0) | (UINT64)word_at(&needs, 4) << 32;
	if (object->needs & D3D_SHADER_REQUIRES_64_UAVS)
		object->level = D3D_FEATURE_LEVEL_11_1;
	count = word_at(&part, 4);
	if (count > part.size / 4)
		count = part.size / 4;
	for (at = 2; at < count;) {
		const UINT token = word_at(&part, at * 4), opcode = token & 0x7ff;
		const UINT length = opcode == customdata ? word_at(&part, at * 4 + 4) : token >> 24 & 0x7f;
		if (!length)
			break;
		if (opcode == dcl_global_flags && token >> 13 & 1)
			object->needs |= D3D_SHADER_REQUIRES_EARLY_DEPTH_STENCIL;
		if (opcode == dcl_thread_group)
			for (index = 0; index < 3; ++index)
				object->group[index] = word_at(&part, (at + 1 + index) * 4);
		at += length;
	}
	return TRUE;
}

/* The numbers of the description all stand in one part, words in an order of their own. */
static void read_statistics(reflection *object)
{
	D3D11_SHADER_DESC *const desc = &object->desc;
	struct {
		UINT place;
		void *number;
	} const numbers[] = {{0, &desc->InstructionCount}, {1, &desc->TempRegisterCount}, {2, &desc->DefCount}, {3, &desc->DclCount}, {4, &desc->FloatInstructionCount},
		{5, &desc->IntInstructionCount}, {6, &desc->UintInstructionCount}, {7, &desc->StaticFlowControlCount}, {8, &desc->DynamicFlowControlCount},
		{9, &desc->MacroInstructionCount}, {10, &desc->TempArrayCount}, {11, &desc->ArrayInstructionCount}, {12, &desc->CutInstructionCount},
		{13, &desc->EmitInstructionCount}, {14, &desc->TextureNormalInstructions}, {15, &desc->TextureLoadInstructions}, {16, &desc->TextureCompInstructions},
		{17, &desc->TextureBiasInstructions}, {18, &desc->TextureGradientInstructions}, {19, &object->movs}, {20, &object->movcs}, {21, &object->conversions},
		{22, &object->bitwise}, {23, &desc->InputPrimitive}, {24, &desc->GSOutputTopology}, {25, &desc->GSMaxOutputVertexCount}, {28, &object->sample_frequency},
		{29, &desc->cGSInstanceCount}, {30, &desc->cControlPoints}, {31, &desc->HSOutputPrimitive}, {32, &desc->HSPartitioning}, {33, &desc->TessellatorDomain},
		{34, &desc->cBarrierInstructions}, {35, &desc->cInterlockedInstructions}, {36, &desc->cTextureStoreInstructions}};
	chunk part;
	UINT index;
	if (!find_chunk(object, "STAT", &part))
		return;
	for (index = 0; index < ARRAYSIZE(numbers); ++index) {
		const UINT value = word_at(&part, numbers[index].place * 4);
		memcpy(numbers[index].number, &value, sizeof value);
	}
}

/* Direct3D 10 describes the shaders of its own models alone: neither those also meant for older cards nor any with a part it does not know. */
static BOOL known_to_10(const reflection *object)
{
	static const char *const unknown[] = {"Aon9", "ISG1", "OSG1", "SFI0"};
	/* Kinds 0 to 2 are pixel, vertex and geometry shaders. */
	const UINT kind = object->desc.Version >> 16, model = object->desc.Version >> 4 & 15;
	chunk part;
	for (UINT index = 0; index < ARRAYSIZE(unknown); ++index)
		if (find_chunk(object, unknown[index], &part))
			return FALSE;
	return kind <= 2 && model == 4;
}

static HRESULT reflect(const void *data, SIZE_T size, REFIID riid, void **out, reflection_shape shape)
{
	static const char *const inputs[] = {"ISG1", "ISGN", NULL}, *const outputs[] = {"OSG1", "OSG5", "OSGN", NULL}, *const patch[] = {"PSG1", "PCSG", NULL};
	reflection *object;
	chunk part;
	HRESULT result;
	if (!out)
		return E_FAIL;
	if (!is_container(data, size) || size > 0x7fffffff)
		return D3DERR_INVALIDCALL;
	if (FAILED(result = container_request(MODE_CHECK, data, size, 0, NULL, 0, FALSE, NULL)))
		return result;
	if (!IsEqualGUID(riid, &reflection_faces[shape])) {
		if (shape == SHAPE_47)
			return E_INVALIDARG;
		if (!IsEqualGUID(riid, &IID_IUnknown))
			return E_NOINTERFACE;
	}
	if (!(object = ALLOC(sizeof(reflection))) || !(object->data = ALLOC(size))) {
		FREE(object);
		return E_OUTOFMEMORY;
	}
	object->iface.lpVtbl = &reflection_vtbl;
	object->refs = 1;
	object->shape = shape;
	object->size = size;
	memcpy(object->data, data, size);
	if (!read_program(object) || (shape == SHAPE_10 && !known_to_10(object)) || !(find_chunk(object, "ISGN", &part) || find_chunk(object, "ISG1", &part)) ||
		!(find_chunk(object, "OSGN", &part) || find_chunk(object, "OSG5", &part) || find_chunk(object, "OSG1", &part))) {
		free_reflection(object);
		return E_INVALIDARG;
	}
	if (!read_definitions(object) || !read_signature(object, inputs, &object->inputs) || !read_signature(object, outputs, &object->outputs) ||
		!read_signature(object, patch, &object->patch)) {
		free_reflection(object);
		return E_FAIL;
	}
	object->desc.InputParameters = object->inputs.count;
	object->desc.OutputParameters = object->outputs.count;
	object->desc.PatchConstantParameters = object->patch.count;
	read_statistics(object);
	*out = &object->iface;
	return S_OK;
}

EXPORT HRESULT WINAPI D3DReflect(const void *data, SIZE_T size, REFIID riid, void **out)
{
	return reflect(data, size, riid, out, SHAPE_47);
}

/* What the older names of the library stand on, which know the interface by other identifiers. */
EXPORT HRESULT WINAPI raven_reflect_43(const void *data, SIZE_T size, REFIID riid, void **out)
{
	return reflect(data, size, riid, out, SHAPE_43);
}

EXPORT HRESULT WINAPI raven_reflect_42(const void *data, SIZE_T size, REFIID riid, void **out)
{
	return reflect(data, size, riid, out, SHAPE_42);
}

/* D3D10ReflectShader of d3d10.dll. */
EXPORT HRESULT WINAPI raven_reflect_10(const void *data, SIZE_T size, void **out)
{
	return reflect(data, size, &reflection_faces[SHAPE_10], out, SHAPE_10);
}

/* Assembly text of shader models 1 to 3, then what nothing in Raven compiles for: library reflection, compression and traces. */

EXPORT HRESULT WINAPI D3DAssemble(const void *data, SIZE_T size, const char *name, const D3D_SHADER_MACRO *defines, ID3DInclude *include,
	UINT flags, ID3DBlob **shader, ID3DBlob **errors)
{
	const HRESULT invalid_data = (HRESULT)0x88760b59;
	const HRESULT result = run_compile(MODE_ASSEMBLE, data, size, name, CP_ACP, defines, include, "", "", flags, 0, shader, errors);
	return result == E_FAIL ? invalid_data : result;
}

EXPORT HRESULT WINAPI D3DReflectLibrary(const void *data, SIZE_T size, REFIID riid, void **out)
{
	if (out)
		*out = NULL;
	return unimplemented("D3DReflectLibrary");
}

EXPORT HRESULT WINAPI D3DCompressShaders(UINT count, void *shaders, UINT flags, ID3DBlob **out)
{
	if (out)
		*out = NULL;
	return unimplemented("D3DCompressShaders");
}

EXPORT HRESULT WINAPI D3DDecompressShaders(const void *data, SIZE_T size, UINT count, UINT start, UINT *indices, UINT flags,
	ID3DBlob **shaders, UINT *total)
{
	return unimplemented("D3DDecompressShaders");
}

EXPORT HRESULT WINAPI D3DDisassembleRegion(const void *data, SIZE_T size, UINT flags, const char *comments, SIZE_T start, SIZE_T count,
	SIZE_T *finish, ID3DBlob **out)
{
	if (out)
		*out = NULL;
	return unimplemented("D3DDisassembleRegion");
}

EXPORT HRESULT WINAPI D3DDisassemble10Effect(void *effect, UINT flags, ID3DBlob **out)
{
	if (out)
		*out = NULL;
	return unimplemented("D3DDisassemble10Effect");
}

EXPORT HRESULT WINAPI D3DDisassemble11Trace(const void *data, SIZE_T size, void *trace, UINT start, UINT count, UINT flags, ID3DBlob **out)
{
	if (out)
		*out = NULL;
	return unimplemented("D3DDisassemble11Trace");
}

EXPORT HRESULT WINAPI D3DGetTraceInstructionOffsets(const void *data, SIZE_T size, UINT flags, SIZE_T start, SIZE_T count, SIZE_T *offsets,
	SIZE_T *total)
{
	return unimplemented("D3DGetTraceInstructionOffsets");
}

EXPORT HRESULT WINAPI D3DReturnFailure1(void *first, void *second, void *third)
{
	return E_FAIL;
}

EXPORT void WINAPI DebugSetMute(void)
{
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		null_type.iface.lpVtbl = &type_vtbl;
		null_variable.iface.lpVtbl = &variable_vtbl;
		null_buffer.iface.lpVtbl = &buffer_vtbl;
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}
