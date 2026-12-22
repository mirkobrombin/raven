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
