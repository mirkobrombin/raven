/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"
#include <wintrust.h>
#include <mssip.h>

/* The kinds of files that can be signed. A program registers a library for a kind of its own, and the calls here hand each question over to
 * the library of the kind that the subject names. Programs for Windows are read here. */

#define KINDS_KEY L"Software\\Microsoft\\Cryptography\\OID\\EncodingType 0\\"
#define PATH_ROOM 1024

enum { CALL_GET, CALL_PUT, CALL_CREATE, CALL_VERIFY, CALL_REMOVE, CALL_IS_MINE, CALL_IS_MINE_BY_NAME, CALL_CAPABILITIES, CALL_COUNT };

static const WCHAR *const calls[CALL_COUNT] = {L"CryptSIPDllGetSignedDataMsg", L"CryptSIPDllPutSignedDataMsg", L"CryptSIPDllCreateIndirectData",
	L"CryptSIPDllVerifyIndirectData", L"CryptSIPDllRemoveSignedDataMsg", L"CryptSIPDllIsMyFileType", L"CryptSIPDllIsMyFileType2", L"CryptSIPDllGetCaps"};

static const GUID kind_program = {0xc689aab8, 0x8e78, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
static const GUID kind_cabinet = {0xc689aaba, 0x8e78, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
static const GUID kind_flat = {0xde351a42, 0x8e59, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static void kind_key(WCHAR *path, int call, const GUID *kind)
{
	WCHAR *const end = path + wsprintfW(path, L"%s%s\\", KINDS_KEY, calls[call]);
	wsprintfW(end, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", kind->Data1, kind->Data2, kind->Data3, kind->Data4[0], kind->Data4[1],
		kind->Data4[2], kind->Data4[3], kind->Data4[4], kind->Data4[5], kind->Data4[6], kind->Data4[7]);
}

static BOOL put_text(HKEY key, const WCHAR *name, const WCHAR *text)
{
	const LSTATUS status = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR));
	return !status || refuse(status);
}

/* The function under a key: its library stays loaded, as calls to it may come at any time. */
static FARPROC function_under(const WCHAR *path)
{
	WCHAR library[MAX_PATH], wide[256];
	char name[256];
	DWORD library_size = sizeof library, name_size = sizeof wide;
	HMODULE module;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Dll", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, library, &library_size) ||
		RegGetValueW(HKEY_LOCAL_MACHINE, path, L"FuncName", RRF_RT_REG_SZ, NULL, wide, &name_size) ||
		!WideCharToMultiByte(CP_ACP, 0, wide, -1, name, sizeof name, NULL, NULL))
		return NULL;
	if (!(module = GetModuleHandleW(library)))
		module = LoadLibraryW(library);
	return module ? GetProcAddress(module, name) : NULL;
}

static FARPROC function_for(int call, const GUID *kind)
{
	WCHAR path[PATH_ROOM];
	kind_key(path, call, kind);
	return function_under(path);
}

/* ---- programs ---- */

static BOOL read_at(HANDLE file, LONGLONG offset, void *data, DWORD size)
{
	OVERLAPPED place = {0};
	DWORD done = 0;
	place.Offset = (DWORD)offset;
	place.OffsetHigh = (DWORD)(offset >> 32);
	return ReadFile(file, data, size, &done, &place) && done == size;
}

/* Where the certificates of a program lie; an empty place when it has none. */
static BOOL certificates_of(HANDLE file, DWORD *offset, DWORD *size)
{
	IMAGE_DOS_HEADER start;
	IMAGE_DATA_DIRECTORY place;
	DWORD signature, count, directories;
	WORD magic;
	*offset = *size = 0;
	if (!read_at(file, 0, &start, sizeof start) || start.e_magic != IMAGE_DOS_SIGNATURE || start.e_lfanew <= 0 ||
		!read_at(file, start.e_lfanew, &signature, sizeof signature) || signature != IMAGE_NT_SIGNATURE)
		return FALSE;
	const LONGLONG head = (LONGLONG)start.e_lfanew + FIELD_OFFSET(IMAGE_NT_HEADERS, OptionalHeader);
	if (!read_at(file, head, &magic, sizeof magic))
		return TRUE;
	if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
		directories = FIELD_OFFSET(IMAGE_OPTIONAL_HEADER64, DataDirectory);
	else if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
		directories = FIELD_OFFSET(IMAGE_OPTIONAL_HEADER32, DataDirectory);
	else
		return TRUE;
	if (!read_at(file, head + directories - sizeof count, &count, sizeof count) || count <= IMAGE_DIRECTORY_ENTRY_SECURITY ||
		!read_at(file, head + directories + IMAGE_DIRECTORY_ENTRY_SECURITY * sizeof place, &place, sizeof place))
		return TRUE;
	*offset = place.VirtualAddress;
	*size = place.Size;
	return TRUE;
}

static BOOL get_from_program(SIP_SUBJECTINFO *subject, DWORD *encoding, DWORD index, DWORD *size, BYTE *data)
{
	const DWORD head = FIELD_OFFSET(WIN_CERTIFICATE, bCertificate);
	const BOOL own = !subject->hFile || subject->hFile == INVALID_HANDLE_VALUE;
	const HANDLE file = own ? CreateFileW(subject->pwsFileName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL) : subject->hFile;
	WIN_CERTIFICATE found;
	DWORD offset, left, error = ERROR_INVALID_PARAMETER;
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	if (!certificates_of(file, &offset, &left))
		error = ERROR_BAD_EXE_FORMAT;
	for (; left > head && read_at(file, offset, &found, head) && found.dwLength > head && found.dwLength <= left; --index) {
		if (!index) {
			const DWORD needed = found.dwLength - head, room = *size;
			*size = needed;
			error = ERROR_SUCCESS;
			if (data && room < needed)
				error = ERROR_INSUFFICIENT_BUFFER;
			else if (data && !read_at(file, (LONGLONG)offset + head, data, needed))
				error = GetLastError();
			else if (data)
				*encoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
			break;
		}
		const DWORD whole = (found.dwLength + 7) & ~7;
		if (whole >= left)
			break;
		offset += whole;
		left -= whole;
	}
	if (own)
		CloseHandle(file);
	return !error || refuse(error);
}

/* ---- the calls that hand over ---- */

static BOOL names_kind(const SIP_SUBJECTINFO *subject)
{
	return (subject && subject->pgSubjectType) || refuse(ERROR_INVALID_PARAMETER);
}

BOOL WINAPI CryptSIPGetSignedDataMsg(SIP_SUBJECTINFO *subject, DWORD *encoding, DWORD index, DWORD *size, BYTE *data)
{
	if (!names_kind(subject))
		return FALSE;
	const pCryptSIPGetSignedDataMsg get = (pCryptSIPGetSignedDataMsg)function_for(CALL_GET, subject->pgSubjectType);
	if (get)
		return get(subject, encoding, index, size, data);
	if (!IsEqualGUID(subject->pgSubjectType, &kind_program))
		return refuse(TRUST_E_SUBJECT_FORM_UNKNOWN);
	return encoding && size ? get_from_program(subject, encoding, index, size, data) : refuse(ERROR_INVALID_PARAMETER);
}

BOOL WINAPI CryptSIPPutSignedDataMsg(SIP_SUBJECTINFO *subject, DWORD encoding, DWORD *index, DWORD size, BYTE *data)
{
	if (!names_kind(subject))
		return FALSE;
	const pCryptSIPPutSignedDataMsg put = (pCryptSIPPutSignedDataMsg)function_for(CALL_PUT, subject->pgSubjectType);
	return put ? put(subject, encoding, index, size, data) : refuse(TRUST_E_SUBJECT_FORM_UNKNOWN);
}

BOOL WINAPI CryptSIPCreateIndirectData(SIP_SUBJECTINFO *subject, DWORD *size, SIP_INDIRECT_DATA *data)
{
	if (!names_kind(subject))
		return FALSE;
	const pCryptSIPCreateIndirectData create = (pCryptSIPCreateIndirectData)function_for(CALL_CREATE, subject->pgSubjectType);
	return create ? create(subject, size, data) : refuse(TRUST_E_SUBJECT_FORM_UNKNOWN);
}

BOOL WINAPI CryptSIPVerifyIndirectData(SIP_SUBJECTINFO *subject, SIP_INDIRECT_DATA *data)
{
	if (!names_kind(subject))
		return FALSE;
	const pCryptSIPVerifyIndirectData verify = (pCryptSIPVerifyIndirectData)function_for(CALL_VERIFY, subject->pgSubjectType);
	return verify ? verify(subject, data) : refuse(TRUST_E_SUBJECT_FORM_UNKNOWN);
}

BOOL WINAPI CryptSIPRemoveSignedDataMsg(SIP_SUBJECTINFO *subject, DWORD index)
{
	if (!names_kind(subject))
		return FALSE;
	const pCryptSIPRemoveSignedDataMsg remove = (pCryptSIPRemoveSignedDataMsg)function_for(CALL_REMOVE, subject->pgSubjectType);
	return remove ? remove(subject, index) : refuse(TRUST_E_SUBJECT_FORM_UNKNOWN);
}

/* ---- the kinds that are registered ---- */

BOOL WINAPI CryptSIPAddProvider(SIP_ADD_NEWPROVIDER *provider)
{
	if (!provider || provider->cbStruct < sizeof *provider || !provider->pgSubject || !provider->pwszDLLFileName || !provider->pwszGetFuncName ||
		!provider->pwszPutFuncName || !provider->pwszCreateFuncName || !provider->pwszVerifyFuncName || !provider->pwszRemoveFuncName)
		return refuse(ERROR_INVALID_PARAMETER);
	const WCHAR *const names[] = {provider->pwszGetFuncName, provider->pwszPutFuncName, provider->pwszCreateFuncName, provider->pwszVerifyFuncName,
		provider->pwszRemoveFuncName, provider->pwszIsFunctionName, provider->pwszIsFunctionNameFmt2};
	for (int call = 0; call < (int)ARRAYSIZE(names); ++call) {
		WCHAR path[PATH_ROOM];
		HKEY key;
		if (!names[call])
			continue;
		kind_key(path, call, provider->pgSubject);
		const LSTATUS status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);
		if (status)
			return refuse(status);
		const BOOL done = put_text(key, L"Dll", provider->pwszDLLFileName) && put_text(key, L"FuncName", names[call]);
		RegCloseKey(key);
		if (!done)
			return FALSE;
	}
	return TRUE;
}

/* Every call of the kind goes, and one that was not there is told as a failure after that. */
BOOL WINAPI CryptSIPRemoveProvider(GUID *kind)
{
	LSTATUS failure = ERROR_SUCCESS;
	if (!kind)
		return refuse(ERROR_INVALID_PARAMETER);
	for (int call = 0; call < CALL_COUNT; ++call) {
		WCHAR path[PATH_ROOM];
		kind_key(path, call, kind);
		const LSTATUS status = RegDeleteKeyW(HKEY_LOCAL_MACHINE, path);
		if (status)
			failure = status;
	}
	return !failure || refuse(failure);
}

/* The calls of a kind are the ones that hand over: the library itself is loaded when one is made. */
BOOL WINAPI CryptSIPLoad(const GUID *kind, DWORD flags, SIP_DISPATCH_INFO *dispatch)
{
	WCHAR path[PATH_ROOM];
	HKEY key;
	if (!kind || flags || !dispatch)
		return refuse(ERROR_INVALID_PARAMETER);
	if (!IsEqualGUID(kind, &kind_program)) {
		kind_key(path, CALL_GET, kind);
		if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key))
			return refuse(TRUST_E_SUBJECT_FORM_UNKNOWN);
		RegCloseKey(key);
	}
	dispatch->hSIP = NULL;
	dispatch->pfGet = CryptSIPGetSignedDataMsg;
	dispatch->pfPut = CryptSIPPutSignedDataMsg;
	dispatch->pfCreate = CryptSIPCreateIndirectData;
	dispatch->pfVerify = CryptSIPVerifyIndirectData;
	dispatch->pfRemove = CryptSIPRemoveSignedDataMsg;
	return TRUE;
}

/* ---- which kind a file is ---- */

/* Asks the registered libraries whether the file is one of theirs. */
static BOOL claimed(int call, HANDLE file, const WCHAR *name, GUID *kind)
{
	WCHAR path[PATH_ROOM], id[40];
	BOOL mine = FALSE;
	HKEY key;
	wsprintfW(path, L"%s%s", KINDS_KEY, calls[call]);
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key))
		return FALSE;
	for (DWORD at = 0, length = ARRAYSIZE(id); !mine; ++at, length = ARRAYSIZE(id)) {
		const LSTATUS status = RegEnumKeyExW(key, at, id, &length, NULL, NULL, NULL, NULL);
		if (status == ERROR_MORE_DATA)
			continue;
		if (status)
			break;
		wsprintfW(path, L"%s%s\\%s", KINDS_KEY, calls[call], id);
		const FARPROC function = function_under(path);
		if (function)
			mine = call == CALL_IS_MINE ? ((pfnIsFileSupported)function)(file, kind) : ((pfnIsFileSupportedName)function)((WCHAR *)name, kind);
	}
	RegCloseKey(key);
	return mine;
}

static BOOL kind_of_file(const WCHAR *name, HANDLE given, GUID *kind, BOOL flat)
{
	const BOOL own = !given || given == INVALID_HANDLE_VALUE;
	LARGE_INTEGER size;
	DWORD start, offset, length, error = ERROR_SUCCESS;
	if ((!name && own) || !kind)
		return refuse(ERROR_INVALID_PARAMETER);
	ZeroMemory(kind, sizeof *kind);
	const HANDLE file = own ? CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL) : given;
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	if (!GetFileSizeEx(file, &size))
		error = GetLastError();
	else if (size.QuadPart < (LONGLONG)sizeof start)
		error = ERROR_INVALID_PARAMETER;
	else if (!read_at(file, 0, &start, sizeof start))
		error = GetLastError();
	else if (start == 0x4643534d)
		*kind = kind_cabinet;
	else if (certificates_of(file, &offset, &length))
		*kind = kind_program;
	else if (!claimed(CALL_IS_MINE, file, name, kind) && !(name && claimed(CALL_IS_MINE_BY_NAME, file, name, kind)))
		error = TRUST_E_SUBJECT_FORM_UNKNOWN;
	if (!own) {
		const LARGE_INTEGER first = {{0}};
		SetFilePointerEx(file, first, NULL, FILE_BEGIN);
	} else {
		CloseHandle(file);
	}
	if (error && flat) {
		*kind = kind_flat;
		return TRUE;
	}
	return !error || refuse(error);
}

BOOL WINAPI CryptSIPRetrieveSubjectGuid(LPCWSTR name, HANDLE file, GUID *kind)
{
	return kind_of_file(name, file, kind, FALSE);
}

/* A catalog may list any file: one that is of no kind is a plain row of bytes. */
BOOL WINAPI CryptSIPRetrieveSubjectGuidForCatalogFile(LPCWSTR name, HANDLE file, GUID *kind)
{
	return kind_of_file(name, file, kind, TRUE);
}
