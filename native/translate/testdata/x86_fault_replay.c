// Runs the cases of memory_fault_test (its CASES argument) on an x86-64 CPU under Linux: the instructions before the one in question alone,
// all of them, all with the case's pages protected, and on from the fault once they are not. A "raised" case is one that no page's
// protection changes. Writes to ACCESSES whether each kind of fault was a read or a write, whether an operand that is not aligned raises
// #GP, and how the raised cases ended, the lines of x86_fault_access.txt, and prints where the CPU did something else than the translator,
// each kind once with how many cases had it.
//
//   clang -O1 -mno-red-zone -fcf-protection=none -o x86_fault_replay x86_fault_replay.c && ./x86_fault_replay CASES ACCESSES
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

enum { code_size = 32 << 20, page = 0x4000, window = 1024 };
static const uint64_t segment = 0x12348; // Checker::segment_base
struct state {
	uint64_t gpr[16], rip, flags;
	uint32_t mxcsr;
	uint16_t fcw, fsw;
	uint8_t ftw;
	uint8_t st[8][10];
	uint64_t v[16][4];
};
struct result {
	int signal;
	uint64_t trap, error, cr2;
	struct state s;
};
static uint8_t *base;
static struct state initial, *to_load;
static struct result now;
static uint64_t host_fs, guest_fs;
static volatile int in_guest;
static greg_t host_gregs[NGREG];
static uint8_t host_fp[16384];
static size_t host_fp_size;
static const int reg_of[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI, REG_R8, REG_R9, REG_R10, REG_R11,
	REG_R12, REG_R13, REG_R14, REG_R15};

static void copy(void *to, const void *from, size_t n)
{
	uint8_t *t = to;
	const uint8_t *f = from;
	__asm__ volatile("rep movsb" : "+D"(t), "+S"(f), "+c"(n) : : "memory");
}

__attribute__((no_stack_protector)) static void handler(int signal, siginfo_t *info, void *opaque)
{
	__asm__ volatile("wrfsbase %0" : : "r"(host_fs));
	(void)info;
	ucontext_t *u = opaque;
	greg_t *g = u->uc_mcontext.gregs;
	uint8_t *fp = (uint8_t *)u->uc_mcontext.fpregs;
	if (!in_guest) {
		if (signal != SIGTRAP) {
			struct sigaction action = {.sa_handler = SIG_DFL};
			sigaction(signal, &action, NULL);
			return;
		}
		uint32_t size;
		copy(&size, fp + 464 + 4, 4);
		host_fp_size = size;
		if (size > sizeof host_fp)
			_exit(9);
		copy(host_fp, fp, size);
		copy(host_gregs, g, sizeof host_gregs);
		for (int r = 0; r < 16; ++r)
			g[reg_of[r]] = (greg_t)to_load->gpr[r];
		g[REG_RIP] = (greg_t)to_load->rip;
		g[REG_EFL] = (greg_t)to_load->flags;
		copy(fp, &to_load->fcw, 2);
		copy(fp + 2, &to_load->fsw, 2);
		fp[4] = to_load->ftw;
		copy(fp + 24, &to_load->mxcsr, 4);
		uint64_t have;
		copy(&have, fp + 512, 8);
		have |= 7;
		copy(fp + 512, &have, 8);
		for (int r = 0; r < 8; ++r)
			copy(fp + 32 + 16 * r, to_load->st[r], 10);
		for (int r = 0; r < 16; ++r) {
			copy(fp + 160 + 16 * r, to_load->v[r], 16);
			copy(fp + 576 + 16 * r, to_load->v[r] + 2, 16);
		}
		in_guest = 1;
		__asm__ volatile("wrgsbase %0" : : "r"(segment));
		__asm__ volatile("wrfsbase %0" : : "r"(guest_fs));
		return;
	}
	in_guest = 0;
	now.signal = signal;
	now.trap = (uint64_t)g[REG_TRAPNO];
	now.error = (uint64_t)g[REG_ERR];
	now.cr2 = (uint64_t)g[REG_CR2];
	for (int r = 0; r < 16; ++r)
		now.s.gpr[r] = (uint64_t)g[reg_of[r]];
	now.s.rip = (uint64_t)g[REG_RIP];
	now.s.flags = (uint64_t)g[REG_EFL] & ~UINT64_C(0x10000);
	copy(&now.s.fcw, fp, 2);
	copy(&now.s.fsw, fp + 2, 2);
	now.s.ftw = fp[4];
	copy(&now.s.mxcsr, fp + 24, 4);
	uint64_t have;
	copy(&have, fp + 512, 8);
	for (int r = 0; r < 8; ++r)
		copy(now.s.st[r], fp + 32 + 16 * r, 10);
	for (int r = 0; r < 16; ++r) {
		copy(now.s.v[r], fp + 160 + 16 * r, 16);
		copy(now.s.v[r] + 2, fp + 576 + 16 * r, 16);
		if (!(have & 2))
			now.s.v[r][0] = now.s.v[r][1] = 0;
		if (!(have & 4))
			now.s.v[r][2] = now.s.v[r][3] = 0;
	}
	copy(g, host_gregs, sizeof host_gregs);
	copy(fp, host_fp, host_fp_size);
}

static void run(const struct state *from, uint64_t rip)
{
	static struct state load;
	load = *from;
	load.rip = rip;
	to_load = &load;
	// A signal's return leaves ID and NT as popfq in the last case set them.
	__asm__ volatile("pushfq; andq $~0x204000, (%%rsp); popfq; int3" : : : "memory", "cc");
}

static uint8_t *page_at(unsigned number) { return base + code_size + (number < 2 ? 2 + number : 3 + number) * (uint64_t)page; }

static void read_memory(uint8_t *to)
{
	memcpy(to, base + code_size + 3 * page - window, 2 * window);
	memcpy(to + 2 * window, base + code_size + 6 * page - window, 2 * window);
}
static void set_memory(const uint8_t *from)
{
	memcpy(base + code_size + 3 * page - window, from, 2 * window);
	memcpy(base + code_size + 6 * page - window, from + 2 * window, 2 * window);
}

// What differs, in the words of Checker::write_case, with flags and the x87 state besides.
static const char *differences(const struct state *a, const struct state *b, const uint8_t *am, const uint8_t *bm)
{
	static char text[1 << 16];
	char *to = text;
	*to = 0;
	for (int r = 0; r < 16; ++r)
		if (a->gpr[r] != b->gpr[r])
			to += sprintf(to, " g%x=%lx", r, a->gpr[r]);
	for (int r = 0; r < 16; ++r)
		if (memcmp(a->v[r], b->v[r], sizeof a->v[r]))
			to += sprintf(to, " v%x= %lx %lx %lx %lx", r, a->v[r][0], a->v[r][1], a->v[r][2], a->v[r][3]);
	for (int i = 0; i < 4 * window; ++i)
		if (am[i] != bm[i])
			to += sprintf(to, " m%x=%02x", i, am[i]);
	if (a->flags != b->flags)
		to += sprintf(to, " flags=%lx", a->flags);
	if (a->mxcsr != b->mxcsr)
		to += sprintf(to, " mxcsr=%x", a->mxcsr);
	if (a->fcw != b->fcw || a->fsw != b->fsw || a->ftw != b->ftw || memcmp(a->st, b->st, sizeof b->st))
		to += sprintf(to, " x87=%x,%x,%x", a->fcw, a->fsw, a->ftw);
	return text;
}

// Texts and how often each came up, in the order they first did.
struct tally {
	char *text[4096];
	unsigned count[4096], used;
};
static void add(struct tally *to, const char *text)
{
	unsigned i = 0;
	while (i < to->used && strcmp(to->text[i], text))
		++i;
	if (i == to->used) {
		if (i == 4096)
			fprintf(stderr, "too many differences, such as %s\n", text), exit(3);
		to->text[to->used++] = strdup(text);
	}
	++to->count[i];
}

static void bytes(const char *text, uint8_t *to)
{
	for (unsigned b; sscanf(text, "%2x", &b) == 1; text += 2)
		*to++ = (uint8_t)b;
}
static uint64_t hex(void) { return strtoull(strtok(NULL, " "), NULL, 16); }

int main(int argc, char **argv)
{
	FILE *in = argc == 3 ? fopen(argv[1], "r") : NULL;
	// HWCAP2_FSGSBASE: the kernel lets a process set the segment bases itself.
	if (!in || !(getauxval(AT_HWCAP2) & 2))
		return puts("usage: x86_fault_replay CASES ACCESSES, on a kernel with FSGSBASE"), 2;
	__asm__ volatile("rdfsbase %0" : "=r"(host_fs));
	guest_fs = 2 * segment;
	stack_t stack = {.ss_size = 1 << 20};
	stack.ss_sp = mmap(NULL, stack.ss_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	sigaltstack(&stack, NULL);
	struct sigaction action = {.sa_sigaction = handler, .sa_flags = SA_SIGINFO | SA_ONSTACK};
	for (int i = 0; i < 5; ++i)
		sigaction((int[]){SIGSEGV, SIGBUS, SIGTRAP, SIGILL, SIGFPE}[i], &action, NULL);
	static char line[1 << 16], text[1 << 17];
	static uint8_t pattern[4 * window], memory[4 * window], left[4 * window], got[4 * window];
	static struct tally accesses, aligned, other;
	unsigned cases = 0, faults = 0, both = 0, same = 0, refused = 0, both_refused = 0, same_refused = 0, raised = 0,
		same_exception = 0, same_raised = 0, skipped = 0, wrong = 0;
	// Linux gives out addresses above 47 bits, to those who ask, where the CPU's have 57: others are canonical there.
	const int wide = (uint64_t)mmap((void *)(UINT64_C(1) << 50), page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) >> 48 == 4;
	while (fgets(line, sizeof line, in)) {
		line[strcspn(line, "\n")] = 0;
		char *rest = line;
		char *head = strsep(&rest, "\t");
		const char *key = strsep(&rest, "\t"), *name = strsep(&rest, "\t"), *address = strsep(&rest, "\t"), *done = rest;
		const char *kind = strtok(head, " ");
		if (!strcmp(kind, "gpr")) {
			for (int r = 0; r < 16; ++r)
				initial.gpr[r] = hex();
		} else if (!strcmp(kind, "flags")) {
			// AF PF N Z C V from bit 5 down.
			const unsigned f = (unsigned)hex();
			initial.flags = 0x202;
			for (int i = 0; i < 6; ++i)
				initial.flags |= f >> i & 1 ? (int[]){2048, 1, 64, 128, 4, 16}[i] : 0;
		} else if (!strcmp(kind, "base")) {
			const uint64_t at = hex();
			if (hex() != page)
				return puts("the cases are of a host with another page size"), 2;
			base = mmap((void *)at, code_size + 8 * page, PROT_READ | PROT_WRITE | PROT_EXEC,
				MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
			if ((uint64_t)base != at)
				return puts("cannot map the cases' memory"), 2;
		} else if (!strcmp(kind, "vectors")) {
			for (int r = 0; r < 16; ++r)
				for (int h = 0; h < 4; ++h)
					initial.v[r][h] = hex();
		} else if (!strcmp(kind, "x87")) {
			initial.fcw = (uint16_t)hex(), initial.fsw = (uint16_t)hex(), initial.mxcsr = 0x1f80;
			// The line has the physical registers, the FXSAVE image those from the top of the stack.
			const int top = initial.fsw >> 11 & 7;
			for (int r = 0; r < 8; ++r) {
				const uint64_t low = hex(), high = hex();
				memcpy(initial.st[(r - top) & 7], &low, 8);
				memcpy(initial.st[(r - top) & 7] + 8, &high, 2);
			}
		} else if (!strcmp(kind, "memory")) {
			bytes(strtok(NULL, " "), pattern);
		} else if (!strcmp(kind, "case") || *kind == 'r') {
			const int always = *kind == 'r';
			if (wide && always) {
				++skipped;
				continue;
			}
			struct state guest = initial;
			const uint64_t alone = hex(), whole = hex(), offset = strtoull(strtok(NULL, " "), NULL, 10);
			bytes(strtok(NULL, " "), base + alone);
			bytes(strtok(NULL, " "), base + whole);
			if (hex())
				guest.flags |= 0x400;
			guest.ftw = (uint8_t)hex();
			const long next = atol(strtok(NULL, " "));
			const uint64_t value = hex();
			memcpy(memory, pattern, sizeof memory);
			if (next >= 0)
				memcpy(memory + next, &value, 8);
			unsigned pages[4], how[4];
			const unsigned count = (unsigned)hex();
			for (unsigned i = 0; i < count; ++i)
				pages[i] = (unsigned)hex(), how[i] = (unsigned)hex();
			for (const char *field; (field = strtok(NULL, " "));) {
				const unsigned r = (unsigned)strtoul(field + 1, NULL, 16);
				if (*field == 'g')
					guest.gpr[r] = hex();
				else
					for (int h = 0; h < 4; ++h)
						guest.v[r][h] = hex();
			}
			++cases;
			const double doubles[] = {1.75, -2.5};
			memcpy(base + code_size + 32, doubles, sizeof doubles);
			set_memory(memory);
			run(&guest, (uint64_t)base + alone);
			const struct result before = now;
			run(&guest, (uint64_t)base + whole);
			const struct result expected = now;
			read_memory(left);
			if (always) {
				if (before.signal != SIGTRAP)
					return printf("%s: signal %d before it\n", name, before.signal), 1;
				++raised;
				const int page_fault = expected.trap == 14;
				const char *what = expected.trap == 13 ? "#GP" : expected.trap == 12 ? "#SS" : !page_fault ? "nothing" :
					expected.error & 2 ? "write" : "read";
				sprintf(text, "%s\t%s", key, what), add(&accesses, text);
				if (*what != 'n' && expected.s.rip != (uint64_t)base + whole + offset)
					printf("%s: %s at another instruction\n", name, what), ++wrong;
				if (page_fault ? !*address || *address == '#' || strtoull(address, NULL, 16) != expected.cr2 - (uint64_t)base :
					strcmp(address, *what == 'n' ? "" : what)) {
					sprintf(text, "%s\t%s, the translator %s", key, what, !*address ? "nothing" : *address == '#' ? address : "a page fault"),
						add(&other, text);
					continue;
				}
				++same_exception;
				const char *differs = differences(&expected.s, &before.s, left, memory);
				if (*what != 'n' && strcmp(differs, done))
					sprintf(text, "%s\tat the %s the CPU has%s, the translator%s", name, what, differs, done), add(&other, text);
				else
					++same_raised;
				continue;
			}
			set_memory(memory);
			for (unsigned i = 0; i < count; ++i)
				mprotect(page_at(pages[i]), page, how[i] ? PROT_READ : PROT_NONE);
			run(&guest, (uint64_t)base + whole);
			for (unsigned i = 0; i < count; ++i)
				mprotect(page_at(pages[i]), page, PROT_READ | PROT_WRITE);
			const struct result fault = now;
			read_memory(got);
			if (before.signal != SIGTRAP)
				return printf("%s: signal %d before it\n", name, before.signal), 1;
			// 13: #GP. For an operand that is not aligned it comes whatever the pages allow.
			const int refuses = !strcmp(address, "#GP");
			if (fault.trap == 13) {
				++refused;
				if (expected.trap != 13 || fault.s.rip != (uint64_t)base + whole + offset) {
					printf("%s: #GP at another instruction, or only with its pages protected\n", name), ++wrong;
					continue;
				}
				add(&aligned, key);
				if (!refuses) {
					sprintf(text, "%s\t#GP, and not in the translator", key), add(&other, text);
					continue;
				}
				++both_refused;
				const char *differs = differences(&fault.s, &before.s, got, memory);
				if (strcmp(differs, done))
					sprintf(text, "%s\tat the #GP the CPU has%s, the translator%s", name, differs, done), add(&other, text);
				else
					++same_refused;
				continue;
			}
			if (refuses)
				sprintf(text, "%s\tno #GP, but in the translator", key), add(&other, text);
			// 14: #PF, whose error code has bit 1 set for a write.
			if (fault.signal != SIGSEGV || fault.trap != 14) {
				if (*address && !refuses)
					sprintf(text, "%s\texception %lu, not a page fault", key, fault.trap), add(&other, text);
				continue;
			}
			++faults;
			if (fault.s.rip != (uint64_t)base + whole + offset) {
				printf("%s: faults at another instruction\n", name), ++wrong;
				continue;
			}
			sprintf(text, "%s\t%s", key, fault.error & 2 ? "write" : "read"), add(&accesses, text);
			const char *differs = differences(&fault.s, &before.s, got, memory);
			if (!*address || refuses) {
				sprintf(text, "%s\tfaults, and not in the translator", key), add(&other, text);
			} else {
				++both;
				const long further = (long)(strtoull(address, NULL, 16) - (fault.cr2 - (uint64_t)base));
				if (further)
					sprintf(text, "%s\tthe translator's address is %ld from the CPU's", key, further), add(&other, text);
				if (strcmp(differs, done))
					sprintf(text, "%s\tat the fault the CPU has%s, the translator%s", name, differs, done), add(&other, text);
				else
					++same;
			}
			run(&fault.s, fault.s.rip);
			read_memory(got);
			differs = differences(&now.s, &expected.s, got, left);
			if (now.signal != expected.signal || now.s.rip != expected.s.rip)
				sprintf(text, "%s\tgoing on after the fault ends elsewhere than no fault", name), add(&other, text);
			else if (*differs)
				sprintf(text, "%s\tgoing on after the fault leaves%s, unlike no fault", name, differs), add(&other, text);
		}
	}
	for (unsigned i = 0; i < accesses.used; ++i)
		for (unsigned j = 0; j < i; ++j)
			if (!strncmp(accesses.text[i], accesses.text[j], strchr(accesses.text[i], '\t') + 1 - accesses.text[i]))
				printf("%s: another answer before\n", accesses.text[i]), ++wrong;
	if (!faults || wrong)
		return printf("%u cases, %u page faults, no answers from them\n", cases, faults), 1;
	FILE *out = fopen(argv[2], "w");
	for (unsigned i = 0; out && i < accesses.used; ++i) {
		const size_t key = strcspn(accesses.text[i], "\t");
		unsigned j = 0;
		while (j < aligned.used && (strncmp(aligned.text[j], accesses.text[i], key) || aligned.text[j][key]))
			++j;
		fprintf(out, "%s%s\n", accesses.text[i], j < aligned.used ? ", aligned" : "");
	}
	if (!out || ferror(out) | fclose(out))
		return perror(argv[2]), 2;
	printf("%u cases, %u page faults, %u of them in the translator too, %u of those with the same state\n", cases, faults, both, same);
	printf("%u #GP, %u of them in the translator too, %u of those with the same state\n", refused, both_refused, same_refused);
	printf("%u cases no page changes, %u with the same end in the translator, %u of those with the same state\n", raised, same_exception,
		same_raised);
	if (wide)
		printf("57-bit addresses: %u cases left out\n", skipped);
	for (unsigned i = 0; i < other.used; ++i)
		printf("%s\t%u\n", other.text[i], other.count[i]);
	return 0;
}
