// The debugger engine as a program uses it on itself, to name the calls that led somewhere: attached without debugging, it names functions
// and modules, reads memory and walks the stack. Returns 0, or the line of the check that failed.
#include <initguid.h>
#include <windows.h>
#include <dbgeng.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static IDebugClient *client;
static IDebugControl *control;
static IDebugSymbols *symbols;

static int names(void)
{
	char text[256] = "", little[8];
	ULONG size = 0, index = 99;
	ULONG64 distance = 99, address = 0, base = 0;
	const ULONG64 sleep = (ULONG_PTR)GetProcAddress(GetModuleHandleA("kernel32"), "Sleep");
	CHECK(symbols->lpVtbl->GetNameByOffset(symbols, sleep, text, sizeof text, &size, &distance) == S_OK);
	CHECK(!lstrcmpiA(text, "kernel32!Sleep") && size == sizeof "kernel32!Sleep" && !distance);
	CHECK(symbols->lpVtbl->GetNameByOffset(symbols, sleep, little, sizeof little, &size, NULL) == S_FALSE);
	CHECK(!lstrcmpiA(little, "kernel3") && size == sizeof "kernel32!Sleep");
	CHECK(FAILED(symbols->lpVtbl->GetNameByOffset(symbols, 16, text, sizeof text, &size, NULL)));
	CHECK(symbols->lpVtbl->GetOffsetByName(symbols, "kernel32!Sleep", &address) == S_OK && address == sleep);
	CHECK(FAILED(symbols->lpVtbl->GetLineByOffset(symbols, sleep, &index, text, sizeof text, &size, NULL)));
	CHECK(symbols->lpVtbl->GetModuleByModuleName(symbols, "kernel32", 0, &index, &base) == S_OK);
	CHECK(base == (ULONG_PTR)GetModuleHandleA("kernel32"));
	CHECK(symbols->lpVtbl->GetModuleByIndex(symbols, index, &address) == S_OK && address == base);
	CHECK(symbols->lpVtbl->GetModuleByOffset(symbols, sleep, 0, NULL, &address) == S_OK && address == base);
	CHECK(symbols->lpVtbl->GetModuleNames(symbols, DEBUG_ANY_ID, base, NULL, 0, NULL, text, sizeof text, NULL, NULL, 0, NULL) == S_OK);
	CHECK(!lstrcmpiA(text, "kernel32"));
	return 0;
}

static __declspec(noinline) int stack_of(void)
{
	DEBUG_STACK_FRAME frames[8];
	ULONG filled = 0;
	const ULONG64 self = (ULONG_PTR)GetModuleHandleA(NULL);
	BOOL found = FALSE;
	CHECK(control->lpVtbl->GetStackTrace(control, 0, 0, 0, frames, 8, &filled) == S_OK && filled > 1);
	for (ULONG index = 0; index < filled; ++index)
		found |= frames[index].InstructionOffset - self < 0x100000;
	CHECK(found && frames[1].FrameNumber == 1);
	return 0;
}

int raven_entry(void)
{
	IDebugDataSpaces *data;
	IDebugSystemObjects *system;
	void *none = &none;
	char text[MAX_PATH];
	WORD magic = 0;
	ULONG done = 0, id = 0, type = 0;
	ULONG64 address;
	CHECK(DebugCreate(&IID_IDebugClient, (void **)&client) == S_OK);
	CHECK(client->lpVtbl->QueryInterface(client, &IID_IDebugControl, (void **)&control) == S_OK);
	CHECK(client->lpVtbl->QueryInterface(client, &IID_IDebugSymbols, (void **)&symbols) == S_OK);
	CHECK(control->lpVtbl->QueryInterface(control, &IID_IDebugDataSpaces, (void **)&data) == S_OK);
	CHECK(control->lpVtbl->QueryInterface(control, &IID_IDebugSystemObjects, (void **)&system) == S_OK);
	CHECK(client->lpVtbl->QueryInterface(client, &IID_IDispatch, &none) == E_NOINTERFACE && !none);
	CHECK(symbols->lpVtbl->GetNameByOffset(symbols, (ULONG_PTR)raven_entry, text, sizeof text, NULL, NULL) == E_UNEXPECTED);
	CHECK(client->lpVtbl->AttachProcess(client, 0, GetCurrentProcessId(), DEBUG_ATTACH_NONINVASIVE | DEBUG_ATTACH_NONINVASIVE_NO_SUSPEND) == S_OK);
	CHECK(control->lpVtbl->WaitForEvent(control, DEBUG_WAIT_DEFAULT, INFINITE) == S_OK);
	int failed = names();
	if (failed || (failed = stack_of()))
		return failed;
	CHECK(data->lpVtbl->ReadVirtual(data, (ULONG_PTR)GetModuleHandleA(NULL), &magic, sizeof magic, &done) == S_OK);
	CHECK(magic == IMAGE_DOS_SIGNATURE && done == sizeof magic);
	CHECK(system->lpVtbl->GetCurrentProcessSystemId(system, &id) == S_OK && id == GetCurrentProcessId());
	CHECK(control->lpVtbl->GetActualProcessorType(control, &type) == S_OK);
	CHECK(type == (sizeof(void *) == 8 ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386));
	/* What the engine does not do says so, and leaves the stack as it should. */
	for (int round = 0; round < 1000; ++round)
		CHECK(FAILED(control->lpVtbl->Disassemble(control, 0, 0, text, sizeof text, NULL, &address)));
	CHECK(client->lpVtbl->DetachProcesses(client) == S_OK);
	CHECK(control->lpVtbl->WaitForEvent(control, DEBUG_WAIT_DEFAULT, 0) == E_UNEXPECTED);
	data->lpVtbl->Release(data);
	system->lpVtbl->Release(system);
	symbols->lpVtbl->Release(symbols);
	control->lpVtbl->Release(control);
	CHECK(!client->lpVtbl->Release(client));
	return 0;
}
