// A 32-bit thread that blocks in a wait while another thread makes its own calls finds ebx, esi, edi and ebp as it left them, as stdcall
// promises: CoreMessaging waits on a reply this way while its worker threads run. The exit code names the wait that lost a register.
#include <windows.h>

static HANDLE ready, answered;

static DWORD WINAPI worker(void *unused)
{
	(void)unused;
	for (int round = 0; round < 6; ++round) {
		WaitForSingleObject(ready, INFINITE);
		for (int call = 0; call < 50; ++call)
			GetCurrentThreadId(), GetLastError(), SetLastError(call);
		SetEvent(answered);
	}
	return 0;
}

// keeps_registers(function, handle, argument) calls function(handle, argument) with known values in the registers it must keep and
// returns 1 when they and the stack pointer came back as they went.
int keeps_registers(void *function, ULONG_PTR handle, ULONG_PTR argument);
__asm__(".text\n.globl _keeps_registers\n_keeps_registers:\n"
	"\tpushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n"
	"\tmovl %esp, %ebp\n\tpushl 28(%ebp)\n\tpushl 24(%ebp)\n\tmovl 20(%ebp), %eax\n"
	"\tmovl $0x0b0b0b0b, %ebx\n\tmovl $0x0e0e0e0e, %esi\n\tmovl $0x0d0d0d0d, %edi\n\tcall *%eax\n"
	"\txorl %eax, %eax\n\tcmpl %ebp, %esp\n\tjne 1f\n\tcmpl $0x0b0b0b0b, %ebx\n\tjne 1f\n\tcmpl $0x0e0e0e0e, %esi\n\tjne 1f\n"
	"\tcmpl $0x0d0d0d0d, %edi\n\tjne 1f\n\tincl %eax\n"
	"1:\tmovl %ebp, %esp\n\tpopl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n");

int raven_entry(void)
{
	ready = CreateEventW(0, FALSE, FALSE, 0);
	answered = CreateEventW(0, FALSE, FALSE, 0);
	if (!ready || !answered || !CreateThread(0, 0, worker, 0, 0, 0))
		return 1;
	HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	void *single = (void *)GetProcAddress(kernel, "WaitForSingleObject"), *sleep_ex = (void *)GetProcAddress(kernel, "SleepEx");
	for (int round = 0; round < 3; ++round) {
		SetEvent(ready);
		if (!keeps_registers(single, (ULONG_PTR)answered, INFINITE))
			return 2;
		SetEvent(ready);
		if (!keeps_registers(sleep_ex, 20, FALSE))
			return 3;
		WaitForSingleObject(answered, INFINITE);
	}
	return 0;
}
