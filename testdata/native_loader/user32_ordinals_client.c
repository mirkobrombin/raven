// user32's private entry points that WinUI's input libraries look up by number take as many arguments as their callers push: a 32-bit
// call must come back with the stack where it was. The exit code names the number that moved it.
#include <windows.h>

// balanced(function, count) pushes count zero words, calls function and returns 1 when the stack pointer came back to where it was.
int balanced(void *function, int count);
__asm__(".text\n.globl _balanced\n_balanced:\n"
	"\tpushl %ebp\n\tpushl %ebx\n\tmovl %esp, %ebp\n\tmovl 12(%ebp), %eax\n\tmovl 16(%ebp), %ecx\n"
	"\tsubl $64, %esp\n\tmovl %esp, %ebx\n"
	"1:\ttestl %ecx, %ecx\n\tjz 2f\n\tpushl $0\n\tdecl %ecx\n\tjmp 1b\n"
	"2:\tcall *%eax\n\txorl %eax, %eax\n\tcmpl %ebx, %esp\n\tsete %al\n\tmovl %ebp, %esp\n\tpopl %ebx\n\tpopl %ebp\n\tret\n");

int raven_entry(void)
{
	static const struct { WORD number; int arguments; } entries[] = {{2546, 1}, {2557, 3}, {2561, 0}};
	HMODULE user = LoadLibraryW(L"user32.dll");
	if (!user)
		return 1;
	for (int at = 0; at < 3; ++at) {
		void *function = (void *)GetProcAddress(user, MAKEINTRESOURCEA(entries[at].number));
		if (!function)
			return 10 + at;
		if (!balanced(function, entries[at].arguments))
			return 20 + at;
	}
	return 0;
}
