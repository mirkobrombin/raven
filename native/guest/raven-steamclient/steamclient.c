/* SPDX-License-Identifier: MIT
 * See LICENSES/MIT.txt.
 */
/* steamclient64.dll: the Steam client interfaces a game reaches through steam_api64.dll, each method handed to the Linux Steam client
 * that the runtime loads (ravenhost.dll). The vtables follow the Microsoft layout; interfaces.inc is generated. */
#include <windows.h>

__declspec(dllimport) UINT64 WINAPI RavenSteamCreateInterface(const char *version);
__declspec(dllimport) UINT64 WINAPI RavenSteamCall(UINT64 object, DWORD method, const UINT64 *words, DWORD count);
__declspec(dllimport) BOOL WINAPI RavenSteamGetCallback(int pipe, void *message);
__declspec(dllimport) void WINAPI RavenSteamCallbackData(int pipe, void *data, DWORD size);
__declspec(dllimport) BOOL WINAPI RavenSteamFreeLastCallback(int pipe);
__declspec(dllimport) BOOL WINAPI RavenSteamGetAPICallResult(int pipe, UINT64 call, void *data, int size, int id, BOOLEAN *failed);
__declspec(dllimport) void WINAPI RavenSteamReleaseThreadLocalMemory(int exiting);
__declspec(dllimport) BOOL WINAPI RavenSteamIsKnownInterface(const char *version);
__declspec(dllimport) void WINAPI RavenSteamNotifyMissingInterface(int pipe, const char *version);

struct steam_object {
	const void *const *vtable;
	UINT64 handle;
	struct steam_object *next;
};

struct steam_interface {
	const char *version;
	const void *const *vtable;
};

struct steam_text {
	struct steam_text *next;
	char text[];
};

struct callback_message {
	int user, id;
	void *data;
	int size;
};

static SRWLOCK lock = SRWLOCK_INIT;
static struct steam_object *objects;
static struct steam_text *texts;
/* The callback data each pipe holds until Steam_FreeLastCallback, as the host keeps one for each pipe. */
static struct {
	int pipe;
	void *data;
} held[8];

#define steam_call(self, method, words) RavenSteamCall((self)->handle, method, words, ARRAYSIZE(words))

static UINT64 steam_float_bits(float value)
{
	union { float value; UINT32 bits; } word = {value};
	return word.bits;
}

static UINT64 steam_double_bits(double value)
{
	union { double value; UINT64 bits; } word = {value};
	return word.bits;
}

static void *steam_wrap(const char *version, UINT64 handle);

/* Byte for byte: lstrcmpA compares by the rules of a language. */
static BOOL same(const char *left, const char *right)
{
	while (*left && *left == *right)
		++left, ++right;
	return *left == *right;
}

/* A string Steam returns stays valid as long as the program runs: each distinct one is kept once. */
static const char *steam_keep(const char *text, UINT64 size)
{
	struct steam_text *kept;
	AcquireSRWLockExclusive(&lock);
	for (kept = texts; kept; kept = kept->next)
		if (same(kept->text, text))
			break;
	if (!kept && (kept = HeapAlloc(GetProcessHeap(), 0, sizeof *kept + size))) {
		CopyMemory(kept->text, text, size);
		kept->text[size - 1] = 0;
		kept->next = texts;
		texts = kept;
	}
	ReleaseSRWLockExclusive(&lock);
	return kept ? kept->text : NULL;
}

/* The two words after the arguments name the buffer for the string; a longer one is asked for again with room for it. */
static const char *steam_text(struct steam_object *self, DWORD method, UINT64 *words, DWORD count)
{
	char buffer[1024], *large;
	const char *kept;
	UINT64 size;
	words[count] = (UINT64)buffer;
	words[count + 1] = sizeof buffer;
	if (!(size = RavenSteamCall(self->handle, method, words, count + 2)))
		return NULL;
	if (size <= sizeof buffer)
		return steam_keep(buffer, size);
	const UINT64 room = size;
	if (!(large = HeapAlloc(GetProcessHeap(), 0, room)))
		return NULL;
	words[count] = (UINT64)large;
	words[count + 1] = room;
	size = RavenSteamCall(self->handle, method, words, count + 2);
	/* The string may have grown between the two calls. */
	if (size > room)
		size = room;
	if (size)
		large[size - 1] = 0;
	kept = size ? steam_keep(large, size) : NULL;
	HeapFree(GetProcessHeap(), 0, large);
	return kept;
}

#include "interfaces.inc"

/* One object for each object of the host, so that the program sees the same pointer for the same interface. */
static void *steam_wrap(const char *version, UINT64 handle)
{
	const struct steam_interface *found = NULL;
	struct steam_object *object;
	if (!handle || !version)
		return NULL;
	for (size_t index = 0; index < ARRAYSIZE(steam_interfaces); ++index)
		if (same(steam_interfaces[index].version, version))
			found = &steam_interfaces[index];
	if (!found)
		return NULL;
	AcquireSRWLockExclusive(&lock);
	for (object = objects; object; object = object->next)
		if (object->handle == handle && object->vtable == found->vtable)
			break;
	if (!object && (object = HeapAlloc(GetProcessHeap(), 0, sizeof *object))) {
		object->vtable = found->vtable;
		object->handle = handle;
		object->next = objects;
		objects = object;
	}
	ReleaseSRWLockExclusive(&lock);
	return object;
}

void *CreateInterface(const char *version, int *code)
{
	void *object = steam_wrap(version, RavenSteamCreateInterface(version));
	if (code)
		*code = !object;
	return object;
}

BOOLEAN Steam_BGetCallback(int pipe, struct callback_message *message, int *unused)
{
	if (!RavenSteamGetCallback(pipe, message))
		return FALSE;
	if (!(message->data = HeapAlloc(GetProcessHeap(), 0, message->size ? message->size : 1))) {
		RavenSteamFreeLastCallback(pipe);
		return FALSE;
	}
	RavenSteamCallbackData(pipe, message->data, message->size);
	AcquireSRWLockExclusive(&lock);
	/* The pipe's own entry, whose data a get without a free leaves behind, or else a vacant one. */
	unsigned at = 0;
	while (at < ARRAYSIZE(held) && !(held[at].data && held[at].pipe == pipe))
		++at;
	if (at == ARRAYSIZE(held)) {
		at = 0;
		while (at < ARRAYSIZE(held) && held[at].data)
			++at;
	}
	if (at < ARRAYSIZE(held)) {
		if (held[at].data)
			HeapFree(GetProcessHeap(), 0, held[at].data);
		held[at].pipe = pipe;
		held[at].data = message->data;
	}
	ReleaseSRWLockExclusive(&lock);
	if (at == ARRAYSIZE(held)) {
		HeapFree(GetProcessHeap(), 0, message->data);
		RavenSteamFreeLastCallback(pipe);
		return FALSE;
	}
	return TRUE;
}

BOOLEAN Steam_FreeLastCallback(int pipe)
{
	AcquireSRWLockExclusive(&lock);
	for (unsigned at = 0; at < ARRAYSIZE(held); ++at)
		if (held[at].data && held[at].pipe == pipe) {
			HeapFree(GetProcessHeap(), 0, held[at].data);
			held[at].data = NULL;
		}
	ReleaseSRWLockExclusive(&lock);
	return RavenSteamFreeLastCallback(pipe);
}

BOOLEAN Steam_GetAPICallResult(int pipe, UINT64 call, void *data, int size, int id, BOOLEAN *failed)
{
	return RavenSteamGetAPICallResult(pipe, call, data, size, id, failed);
}

void Steam_ReleaseThreadLocalMemory(int exiting)
{
	RavenSteamReleaseThreadLocalMemory(exiting);
}

BOOLEAN Steam_IsKnownInterface(const char *version)
{
	return RavenSteamIsKnownInterface(version);
}

void Steam_NotifyMissingInterface(int pipe, const char *version)
{
	RavenSteamNotifyMissingInterface(pipe, version);
}

/* Steam's crash reporter: crashes are not reported to Valve from here. */
void Breakpad_SteamMiniDumpInit(UINT32 version, const char *date, const char *time) {}
void Breakpad_SteamSetAppID(UINT32 app) {}
int Breakpad_SteamSetSteamID(UINT64 user) { return 0; }
int Breakpad_SteamWriteMiniDumpSetComment(const char *comment) { return 0; }
void Breakpad_SteamWriteMiniDumpUsingExceptionInfoWithBuildId(int code, int build) {}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved);

/* Steam's own steamclient64.dll, which the loader maps alone beside this library, runs none of its code, as under Proton: each export this
 * library also has, and its entry point, become a jump here (mov rax, target; jmp rax). A jump that would cover another export or the
 * entry point, or end past the image, and a page that cannot be written fail the load. */
static BOOL steam_jump(BYTE *base, const IMAGE_NT_HEADERS64 *headers, const DWORD *functions, DWORD count, DWORD address, const void *to)
{
	DWORD protection;
	BYTE *from = base + address;
	if (address > headers->OptionalHeader.SizeOfImage - 12)
		return FALSE;
	for (DWORD index = 0; index <= count; ++index) {
		const DWORD other = index < count ? functions[index] : headers->OptionalHeader.AddressOfEntryPoint;
		if (other > address && other - address < 12)
			return FALSE;
	}
	if (!VirtualProtect(from, 12, PAGE_EXECUTE_READWRITE, &protection))
		return FALSE;
	from[0] = 0x48;
	from[1] = 0xb8;
	CopyMemory(from + 2, &to, sizeof to);
	from[10] = 0xff;
	from[11] = 0xe0;
	VirtualProtect(from, 12, protection, &protection);
	FlushInstructionCache(GetCurrentProcess(), from, 12);
	return TRUE;
}

/* What an export of Steam's client that the bridge lacks answers: nothing, where Valve's code, never started, would crash. */
static UINT64 steam_none(void)
{
	return 0;
}

static BOOL steam_redirect(HMODULE self)
{
	/* Only the client mapped from Steam's folder: a steamclient64.dll of the program's own stays as it is. */
	BYTE *base = (BYTE *)GetModuleHandleW(L"C:\\Program Files (x86)\\Steam\\steamclient64.dll");
	if (!base || base == (BYTE *)self)
		return TRUE;
	const IMAGE_NT_HEADERS64 *headers = (const void *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
	const IMAGE_DATA_DIRECTORY *directory = &headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
	if (!directory->VirtualAddress)
		return TRUE;
	const IMAGE_EXPORT_DIRECTORY *exports = (const void *)(base + directory->VirtualAddress);
	const DWORD *names = (const void *)(base + exports->AddressOfNames), *functions = (const void *)(base + exports->AddressOfFunctions);
	const WORD *ordinals = (const void *)(base + exports->AddressOfNameOrdinals);
	for (DWORD index = 0; index < exports->NumberOfNames; ++index) {
		if (ordinals[index] >= exports->NumberOfFunctions)
			continue;
		/* A forwarder's address is its text in the export directory. */
		const DWORD address = functions[ordinals[index]];
		if (!address || (address >= directory->VirtualAddress && address < directory->VirtualAddress + directory->Size))
			continue;
		const FARPROC target = GetProcAddress(self, (const char *)base + names[index]);
		if (!steam_jump(base, headers, functions, exports->NumberOfFunctions, address, target ? (const void *)target : (const void *)steam_none))
			return FALSE;
	}
	return !headers->OptionalHeader.AddressOfEntryPoint ||
		steam_jump(base, headers, functions, exports->NumberOfFunctions, headers->OptionalHeader.AddressOfEntryPoint, (const void *)DllMain);
}

/* What Proton's steam.exe keeps for the game, which Windows' Steam has: the master's lock, the IPC class event, and the semaphores of
 * the DRM's start requests, each answered at once. */
static HANDLE consume, produce;

static DWORD WINAPI steam_answer(void *unused)
{
	LONG previous;
	while (WaitForSingleObject(consume, INFINITE) == WAIT_OBJECT_0)
		ReleaseSemaphore(produce, 1, &previous);
	return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason != DLL_PROCESS_ATTACH)
		return TRUE;
	if (!steam_redirect(instance))
		return FALSE;
	CreateEventW(NULL, FALSE, FALSE, L"Steam3Master_SharedMemLock");
	CreateEventW(NULL, FALSE, FALSE, L"Global\\Valve_SteamIPC_Class");
	/* SREAM is Steam's own spelling, which Proton keeps. */
	consume = CreateSemaphoreW(NULL, 0, 512, L"STEAM_DIPC_CONSUME");
	produce = CreateSemaphoreW(NULL, 1, 512, L"SREAM_DIPC_PRODUCE");
	if (consume && produce)
		CloseHandle(CreateThread(NULL, 0, steam_answer, NULL, 0, NULL));
	return TRUE;
}
