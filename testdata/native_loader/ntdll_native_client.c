/* The native API that stands on the Win32 one: strings, numbers, environment, paths, files, registry, object directories, compression,
 * digests, atoms, the loader and ntdll's own C library, by import and by name. Answers 0, or the number of the check that failed. */
#include <windows.h>

typedef LONG NTSTATUS;
typedef struct {
	USHORT Length, MaximumLength;
	WCHAR *Buffer;
} UNICODE_STRING;
typedef struct {
	ULONG Length;
	HANDLE RootDirectory;
	UNICODE_STRING *ObjectName;
	ULONG Attributes;
	void *SecurityDescriptor, *SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

static HMODULE ntdll;

#define NATIVE(result, name, ...) ((result (NTAPI *)(__VA_ARGS__))GetProcAddress(ntdll, #name))
#define NATIVE_C(result, name, ...) ((result (__cdecl *)(__VA_ARGS__))GetProcAddress(ntdll, #name))
#define TEXT_OF(text) {sizeof text - sizeof(WCHAR), sizeof text, (WCHAR *)text}

static int same(const void *left, const void *right, SIZE_T size)
{
	const BYTE *a = left, *b = right;
	while (size && *a == *b) {
		++a;
		++b;
		--size;
	}
	return !size;
}

static int check_names(void)
{
	static const char *const names[] = {"RtlUpcaseUnicodeString", "NtQueryAttributesFile", "ZwQueryAttributesFile", "NtCreateThreadEx", "ZwCreateThreadEx",
		"RtlQueryRegistryValues", "LdrLoadDll", "RtlRunOnceExecuteOnce", "TpAllocWork", "EtwEventRegister", "RtlAdjustPrivilege", "_snwprintf", "wcsstr",
		"RtlDosPathNameToNtPathName_U", "NtQuerySystemTime", "RtlGetCurrentPeb"};
	for (int index = 0; index < (int)ARRAYSIZE(names); ++index)
		if (!GetProcAddress(ntdll, names[index]))
			return 1 + index;
	/* What only the libraries above have is not ntdll's. */
	if (GetProcAddress(ntdll, "PrivilegeCheck") || GetProcAddress(ntdll, "VirtualAlloc2"))
		return 30;
	return !GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "PrivilegeCheck") ? 31 :
		!GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "VirtualAlloc2") ? 32 : 0;
}

static int check_paths(void)
{
	UNICODE_STRING name = {0};
	WCHAR *file = NULL, folder[MAX_PATH];
	BYTE basic[40];
	if (!NATIVE(BOOLEAN, RtlDosPathNameToNtPathName_U, const WCHAR *, UNICODE_STRING *, WCHAR **, void *)(L"C:\\a\\..\\windows\\x.txt", &name, &file, NULL))
		return 1;
	if (lstrcmpW(name.Buffer, L"\\??\\C:\\windows\\x.txt") || lstrcmpW(file, L"x.txt") || name.Length != 40)
		return 2;
	if (!NATIVE(BOOLEAN, RtlDosPathNameToNtPathName_U, const WCHAR *, UNICODE_STRING *, WCHAR **, void *)(L"\\\\server\\share\\x", &name, NULL, NULL) ||
		lstrcmpW(name.Buffer, L"\\??\\UNC\\server\\share\\x"))
		return 3;
	if (NATIVE(ULONG, RtlDetermineDosPathNameType_U, const WCHAR *)(L"C:x") != 3 || NATIVE(ULONG, RtlIsDosDeviceName_U, const WCHAR *)(L"C:\\nul.txt") != MAKELONG(6, 6))
		return 4;
	/* The Windows folder is a directory, by its native name. */
	GetWindowsDirectoryW(folder, MAX_PATH);
	NATIVE(BOOLEAN, RtlDosPathNameToNtPathName_U, const WCHAR *, UNICODE_STRING *, WCHAR **, void *)(folder, &name, NULL, NULL);
	OBJECT_ATTRIBUTES attributes = {sizeof attributes, NULL, &name, 0x40};
	if (NATIVE(NTSTATUS, NtQueryAttributesFile, OBJECT_ATTRIBUTES *, void *)(&attributes, basic) || !(*(ULONG *)(basic + 32) & FILE_ATTRIBUTE_DIRECTORY))
		return 5;
	return NATIVE(NTSTATUS, ZwQueryAttributesFile, OBJECT_ATTRIBUTES *, void *)(&attributes, basic) ? 6 : 0;
}

static int check_environment(void)
{
	WCHAR *block = NULL, text[64];
	UNICODE_STRING name = TEXT_OF(L"RAVEN_NATIVE"), value = TEXT_OF(L"seven"), source = TEXT_OF(L"<%raven_native%|%none here%>"), target = {0, sizeof text, text};
	if (NATIVE(NTSTATUS, RtlCreateEnvironment, BOOLEAN, WCHAR **)(TRUE, &block) ||
		NATIVE(NTSTATUS, RtlSetEnvironmentVariable, WCHAR **, UNICODE_STRING *, UNICODE_STRING *)(&block, &name, &value))
		return 1;
	if (GetEnvironmentVariableW(L"RAVEN_NATIVE", text, 64))
		return 2;
	if (NATIVE(NTSTATUS, RtlExpandEnvironmentStrings_U, WCHAR *, UNICODE_STRING *, UNICODE_STRING *, ULONG *)(block, &source, &target, NULL) ||
		lstrcmpW(text, L"<seven|%none here%>"))
		return 3;
	return NATIVE(NTSTATUS, RtlDestroyEnvironment, WCHAR *)(block) ? 4 : 0;
}

typedef struct {
	NTSTATUS (NTAPI *routine)(const WCHAR *, ULONG, void *, ULONG, void *, void *);
	ULONG flags;
	const WCHAR *name;
	void *entry;
	ULONG type;
	void *data;
	ULONG size;
} query;

static NTSTATUS NTAPI count_text(const WCHAR *name, ULONG type, void *data, ULONG size, void *context, void *entry)
{
	*(ULONG *)context += type == REG_SZ ? size / sizeof(WCHAR) - 1 : 1000;
	return 0;
}

static int check_registry(void)
{
	static const WCHAR key[] = L"\\Registry\\Machine\\Software\\RavenNative", list[] = L"one\0three\0";
	ULONG number = 7, read = 0, missing = 0, fallback = 9, length = 0;
	if (NATIVE(NTSTATUS, RtlCreateRegistryKey, ULONG, const WCHAR *)(0, key) ||
		NATIVE(NTSTATUS, RtlWriteRegistryValue, ULONG, const WCHAR *, const WCHAR *, ULONG, const void *, ULONG)(0, key, L"n", REG_DWORD, &number, 4) ||
		NATIVE(NTSTATUS, RtlWriteRegistryValue, ULONG, const WCHAR *, const WCHAR *, ULONG, const void *, ULONG)(0, key, L"l", REG_MULTI_SZ, list, sizeof list))
		return 1;
	query table[] = {{NULL, 0x20, L"n", &read}, {NULL, 0x20, L"none", &missing, REG_DWORD, &fallback, 4}, {count_text, 0, L"l"}, {0}};
	if (NATIVE(NTSTATUS, RtlQueryRegistryValues, ULONG, const WCHAR *, query *, void *, void *)(0, key, table, &length, NULL))
		return 2;
	return read != 7 ? 3 : missing != 9 ? 4 : length != 8 ? 5 : 0;
}

static int check_objects(void)
{
	UNICODE_STRING root = TEXT_OF(L"\\??"), drive = TEXT_OF(L"C:"), known = TEXT_OF(L"\\KnownDlls"), missing = TEXT_OF(L"\\None"), target;
	OBJECT_ATTRIBUTES attributes = {sizeof attributes, NULL, &root, 0x40};
	HANDLE directory, link;
	WCHAR text[128];
	BYTE buffer[1024];
	ULONG context = 0, used;
	if (NATIVE(NTSTATUS, NtOpenDirectoryObject, HANDLE *, ULONG, OBJECT_ATTRIBUTES *)(&directory, 3, &attributes))
		return 1;
	attributes.RootDirectory = directory;
	attributes.ObjectName = &drive;
	target = (UNICODE_STRING){0, sizeof text, text};
	if (NATIVE(NTSTATUS, NtOpenSymbolicLinkObject, HANDLE *, ULONG, OBJECT_ATTRIBUTES *)(&link, 1, &attributes) ||
		NATIVE(NTSTATUS, NtQuerySymbolicLinkObject, HANDLE, UNICODE_STRING *, ULONG *)(link, &target, NULL) || text[0] != '\\' || text[1] != 'D')
		return 2;
	attributes.RootDirectory = NULL;
	attributes.ObjectName = &missing;
	if (NATIVE(NTSTATUS, NtOpenDirectoryObject, HANDLE *, ULONG, OBJECT_ATTRIBUTES *)(&link, 3, &attributes) != (NTSTATUS)0xc0000034)
		return 3;
	attributes.ObjectName = &known;
	if (NATIVE(NTSTATUS, NtOpenDirectoryObject, HANDLE *, ULONG, OBJECT_ATTRIBUTES *)(&link, 3, &attributes))
		return 4;
	int found = 0;
	for (;;) {
		const NTSTATUS status = NATIVE(NTSTATUS, NtQueryDirectoryObject, HANDLE, void *, ULONG, BOOLEAN, BOOLEAN, ULONG *, ULONG *)
			(link, buffer, sizeof buffer, TRUE, FALSE, &context, &used);
		if (status == (NTSTATUS)0x8000001a)
			break;
		if (status || context > 100)
			return 5;
		found += !lstrcmpiW(((UNICODE_STRING *)buffer)->Buffer, L"kernel32.dll");
	}
	return found == 1 ? 0 : 6;
}

static int check_data(void)
{
	static BYTE plain[10000], packed[12000], again[10000], work[8192];
	static const BYTE md5[] = {0x90, 0x01, 0x50, 0x98, 0x3c, 0xd2, 0x4f, 0xb0, 0xd6, 0x96, 0x3f, 0x7d, 0x28, 0xe1, 0x7f, 0x72};
	static const BYTE sha[] = {0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e, 0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
	/* The example of the published description of the format. */
	static const BYTE sample[] = {0x38, 0xb0, 0x88, 0x46, 0x23, 0x20, 0x00, 0x20, 0x47, 0x20, 0x41, 0x00, 0x10, 0xa2, 0x47, 0x01, 0xa0, 0x45, 0x20, 0x44,
		0x00, 0x08, 0x45, 0x01, 0x50, 0x79, 0x00, 0xc0, 0x45, 0x20, 0x05, 0x24, 0x13, 0x88, 0x05, 0xb4, 0x02, 0x4a, 0x44, 0xef, 0x03, 0x58, 0x02, 0x8c,
		0x09, 0x16, 0x01, 0x48, 0x45, 0x00, 0xbe, 0x00, 0x9e, 0x00, 0x04, 0x01, 0x18, 0x90, 0x00};
	ULONG size = 0, back = 0, context[64], digest[5];
	for (int index = 0; index < (int)sizeof plain; ++index)
		plain[index] = (BYTE)(index < 5000 ? index / 7 % 50 : (index * 2654435761U) >> 13);
	if (NATIVE(NTSTATUS, RtlCompressBuffer, USHORT, BYTE *, ULONG, BYTE *, ULONG, ULONG, ULONG *, void *)
			(2, plain, sizeof plain, packed, sizeof packed, 4096, &size, work) || size >= sizeof plain)
		return 1;
	if (NATIVE(NTSTATUS, RtlDecompressBuffer, USHORT, BYTE *, ULONG, BYTE *, ULONG, ULONG *)(2, again, sizeof again, packed, size, &back) ||
		back != sizeof plain || !same(plain, again, sizeof plain))
		return 2;
	if (NATIVE(NTSTATUS, RtlDecompressBuffer, USHORT, BYTE *, ULONG, const BYTE *, ULONG, ULONG *)(2, again, sizeof again, sample, sizeof sample, &back) ||
		!same(again, "F# F# G A A G F# E D D E F# F# E E F# F# G A A ", 47))
		return 3;
	NATIVE(void, MD5Init, void *)(context);
	NATIVE(void, MD5Update, void *, const void *, ULONG)(context, "abc", 3);
	NATIVE(void, MD5Final, void *)(context);
	if (!same((BYTE *)context + 88, md5, 16))
		return 4;
	NATIVE(void, A_SHAInit, void *)(context);
	NATIVE(void, A_SHAUpdate, void *, const void *, ULONG)(context, "abc", 3);
	NATIVE(void, A_SHAFinal, void *, ULONG *)(context, digest);
	return same(digest, sha, 20) ? 0 : 5;
}

static int __cdecl by_value(const void *left, const void *right)
{
	return *(const int *)left - *(const int *)right;
}
