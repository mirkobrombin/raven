// Faults of guest memory accesses in this process (memory_fault_check.h), under every memory ordering and with x87 runs where they pay,
// wherever they exist and nowhere, and on several guest threads (memory_fault_threads_check.h); also run in a vCPU by native/hvf's
// hvf_memory_fault_test.
#include "code_cache.h"
#include "memory_fault_check.h"
#include "memory_fault_threads_check.h"
#include "platform.h"
#include "runtime.h"

#include <csignal>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <unistd.h>
#include <utility>

using namespace raven::translate;

namespace {

thread_local memory_fault::Ground *active = nullptr;

void on_fault(int signal, siginfo_t *info, void *opaque)
{
	auto *context = static_cast<ucontext_t *>(opaque);
	HostRegisters registers;
#ifdef __APPLE__
	auto &state = context->uc_mcontext->__ss;
	std::copy(std::begin(state.__x), std::end(state.__x), registers.x);
	registers.x[29] = state.__fp;
	registers.x[30] = state.__lr;
	registers.pc = state.__pc;
	registers.nzcv = state.__cpsr & 0xf0000000;
	const uint64_t syndrome = context->uc_mcontext->__es.__esr;
#else
	auto &state = context->uc_mcontext;
	std::copy(std::begin(state.regs), std::end(state.regs), registers.x);
	registers.pc = state.pc;
	registers.nzcv = state.pstate & 0xf0000000;
	// One of the records after the registers.
	uint64_t syndrome = 0;
	for (size_t at = 0; at + sizeof(esr_context) <= sizeof state.__reserved;) {
		const auto *record = reinterpret_cast<const _aarch64_ctx *>(state.__reserved + at);
		if (record->magic == ESR_MAGIC)
			syndrome = reinterpret_cast<const esr_context *>(record)->esr;
		if (!record->magic || !record->size)
			break;
		at += record->size;
	}
#endif
	const bool write = syndrome >> 6 & 1;
	// No fault has a syndrome of 0: without one, read or write is not known.
	if (!syndrome || !active || !active->fault(registers, reinterpret_cast<uint64_t>(info->si_addr), write)) {
		std::signal(signal, SIG_DFL);
		return;
	}
#ifdef __APPLE__
	std::copy(registers.x, registers.x + 29, state.__x);
	state.__fp = registers.x[29];
	state.__lr = registers.x[30];
	state.__pc = registers.pc;
	state.__cpsr = static_cast<uint32_t>((state.__cpsr & ~0xf0000000u) | registers.nzcv);
#else
	std::copy(registers.x, registers.x + 31, state.regs);
	state.pc = registers.pc;
	state.pstate = (state.pstate & ~0xf0000000ull) | registers.nzcv;
#endif
}

// The range in this process, its x64 code read by the translator alone.
class Range final : public GuestMemory {
public:
	// At address, unless that is 0: then below 2^47, where an x64 program's addresses are. Linux on ARM64 gives out higher ones too.
	// For as many grounds, one after the other.
	explicit Range(uint64_t address = 0, unsigned grounds = 1) : size(grounds * ground_size)
	{
		void *const at = reinterpret_cast<void *>(address ? address : uint64_t(1) << 40);
		void *memory = mmap(at, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		if (memory == MAP_FAILED || (address && memory != at) ||
			reinterpret_cast<uint64_t>(memory) + size > memory_fault::canonical_end)
			throw std::runtime_error("cannot map the guest's memory");
		bytes = static_cast<uint8_t *>(memory);
	}
	~Range() override { munmap(bytes, size); }
	uint8_t *data() const { return bytes; }
	std::span<const uint8_t> code(uint64_t address) const override
	{
		const uint64_t offset = address - reinterpret_cast<uint64_t>(bytes);
		if (offset >= size || offset % ground_size >= memory_fault::Ground::code_size)
			return {};
		return {bytes + offset, static_cast<size_t>(memory_fault::Ground::code_size - offset % ground_size)};
	}
	bool is_native(uint64_t) const override { return false; }
	void write(uint64_t address, const void *from, size_t count) override { std::memcpy(reinterpret_cast<void *>(address), from, count); }
	void read(uint64_t address, void *into, size_t count) const override
	{
		std::memcpy(into, reinterpret_cast<const void *>(address), count);
	}
	void watch_code(uint64_t, size_t, bool) override {}
	size_t watch_granule() const override { return host::page_size(); }
	const uint64_t ground_size = memory_fault::Ground::size(host::page_size());

private:
	size_t size;
	uint8_t *bytes;
};

void protect(uint64_t address, memory_fault::Protection protection)
{
	const int access = protection == memory_fault::Protection::none ? PROT_NONE :
		protection == memory_fault::Protection::read ? PROT_READ : PROT_READ | PROT_WRITE;
	if (mprotect(reinterpret_cast<void *>(address), host::page_size(), access) != 0)
		throw std::runtime_error("mprotect failed");
}

// Runs translated code in this process, so that a runtime has several guest threads here. For this test only: it cannot quiesce a thread,
// and stops none for a split lock.
struct InProcess final : CodeRunner {
	uint32_t enter(uint64_t trampoline, uint64_t state, uint64_t code) override
	{
		return reinterpret_cast<uint32_t (*)(uint64_t, uint64_t)>(trampoline)(state, code);
	}
};

// The cases again with every block out of a cache file: its origins came with it. Half the file gives fewer blocks, and no error.
int check_loaded(Range &range, Runtime &runtime, memory_fault::Ground ground, const std::vector<memory_fault::Line> &lines,
	const memory_fault::Accesses &accesses, const TranslatorOptions &options, const std::string &name)
{
	const std::filesystem::path path = std::filesystem::temp_directory_path() /
		("raven-memory-fault-test-" + std::to_string(getpid()) + ".cache");
	runtime.save_cache(path, 1);
	JitCodeCache cache(64 << 20), half_cache(64 << 20);
	Runtime loaded(range, cache, options), half(range, half_cache, options);
	const size_t blocks = loaded.load_cache(path, 1);
	std::filesystem::resize_file(path, std::filesystem::file_size(path) / 2);
	const size_t fewer = half.load_cache(path, 1);
	std::filesystem::remove(path);
	memory_fault::Report report;
	if (!fewer || fewer >= blocks)
		report.fail("half a cache file", std::to_string(fewer) + " blocks loaded, " + std::to_string(blocks) + " from all of it");
	// The same code at the same addresses.
	memory_fault::Ground again{loaded, loaded.main_thread(), ground.base, ground.host, ground.page, ground.protect, ground.top_byte_ignored,
		0, nullptr, nullptr};
	memory_fault::Ground *const outer = std::exchange(active, &again);
	memory_fault::Checker checker(again, report, accesses);
	memory_fault::corpus_cases(again, checker, report, lines);
	memory_fault::aligned_cases(again, checker, report);
	memory_fault::raised_cases(again, checker, report, lines, false);
	memory_fault::string_cases(again, checker, report, lines);
	active = outer;
	if (loaded.translation_stats().blocks)
		report.fail("a cache file", std::to_string(loaded.translation_stats().blocks) + " blocks were translated again");
	return report.print((name + ", from a cache file").c_str());
}

// The cases on several guest threads (memory_fault_threads_check.h); alone is what the first one did.
int check_several(const memory_fault::Report &alone, const std::vector<memory_fault::Line> &lines, const memory_fault::Accesses &accesses,
	const TranslatorOptions &options, const std::string &name)
{
	// Beside the first thread's, which is still there.
	Range range((uint64_t(1) << 40) + (uint64_t(1) << 30), memory_fault::thread_count);
	JitCodeCache cache(128 << 20);
	memory_fault::Nobody nobody(true);
	Runtime runtime(range, cache, options, &nobody);
	return memory_fault::check_threads(name, alone, lines, accesses, [&](unsigned index, memory_fault::Report &, const auto &body) {
		InProcess runner;
		const memory_fault::Added added(runtime, runner);
		uint8_t *const own = range.data() + index * range.ground_size;
		memory_fault::Ground ground{runtime, added.thread, reinterpret_cast<uint64_t>(own), own, host::page_size(), protect, true};
		active = &ground;
		body(ground);
		active = nullptr;
	});
}

// lock adc and lock sbb compare and swap in a loop, and CF is an input until it ends. The handler plays another thread: it finishes the
// first casal as one that found another value, and leaves the page read-only, so that the next one faults.
void check_contended(memory_fault::Ground &ground, memory_fault::Checker &checker, memory_fault::Report &report)
{
	const uint64_t value = 5, other = 0x0123456789abcdef;
	memory_fault::Guest guest = checker.initial();
	guest.gpr[r9] = ground.operands() - 64;
	uint8_t *const operand = ground.at(guest.gpr[r9]);
	for (const uint8_t opcode : {0x11, 0x19})
		for (const unsigned kind : {0u, 1u}) {
			++report.runs;
			const std::string name = std::string(opcode == 0x11 ? "lock adc" : "lock sbb") + " that lost a race";
			const auto before = [&] { return memory_fault::beginning(kind, r10, ground.next(), ground.data()); };
			const memory_fault::Outcome start = checker.run(ground.add(checker.ended(before())), guest);
			std::vector<uint8_t> code = before();
			const size_t offset = code.size();
			// lock adc [r9], rax, or sbb
			code.insert(code.end(), {0xf0, 0x49, opcode, 0x01});
			const uint64_t whole = ground.add(checker.ended(code));
			uint64_t expected = 0, got = 0;
			std::memcpy(operand, &other, 8);
			checker.run(whole, guest);
			std::memcpy(&expected, operand, 8);
			std::memcpy(operand, &value, 8);
			ground.protect(ground.page_at(0), memory_fault::Protection::read);
			bool lost = false;
			ground.before_fault = [&](HostRegisters &registers, uint64_t) {
				uint32_t word;
				std::memcpy(&word, reinterpret_cast<const void *>(registers.pc), 4);
				// casal xS, xT, [xN]
				if (lost || (word & 0xffe0fc00) != 0xc8e0fc00)
					return false;
				lost = true;
				registers.x[word >> 16 & 31] = other;
				registers.pc += 4;
				ground.protect(ground.page_at(0), memory_fault::Protection::read_write);
				std::memcpy(operand, &other, 8);
				ground.protect(ground.page_at(0), memory_fault::Protection::read);
				return true;
			};
			const memory_fault::Outcome outcome = checker.run(whole, guest);
			ground.before_fault = nullptr;
			ground.protect(ground.page_at(0), memory_fault::Protection::read_write);
			if (!lost || outcome.result.reason != ExitReason::memory_fault || outcome.result.value != whole + offset || !outcome.result.write) {
				report.fail(name, "it did not fault again at its instruction, as a write");
				continue;
			}
			// CF alone: it sets the others.
			if ((outcome.guest.nzcv ^ start.guest.nzcv) >> 29 & 1)
				report.fail(name, "CF changed");
			if (const std::string problem = memory_fault::difference(outcome.guest, start.guest, false); !problem.empty())
				report.fail(name, "at the fault " + problem);
			checker.run(outcome.result.value, outcome.guest);
			std::memcpy(&got, operand, 8);
			if (got != expected)
				report.fail(name, "it leaves " + memory_fault::number(got) + ", not " + memory_fault::number(expected));
		}
}

}

int main(int argc, char **argv)
{
	if (argc < 3) {
		std::fprintf(stderr, "usage: memory_fault_test CORPUS ACCESSES [INSTRUCTIONS_PER_SHAPE [CASES]]\n"
			"CASES: writes the cases there for x86_fault_replay.c, and leaves ACCESSES alone\n");
		return 2;
	}
	if (!host::alternate_floating_point()) {
		std::printf("skipped: this CPU lacks FEAT_AFP\n");
		return 77;
	}
	const std::vector<memory_fault::Line> lines = memory_fault::instructions(argv[1], argc > 3 ? std::stoul(argv[3]) : 1);
	const memory_fault::Accesses accesses = memory_fault::read_accesses(argv[2]);
	if (lines.empty()) {
		std::fprintf(stderr, "no instructions in %s\n", argv[1]);
		return 2;
	}
	struct sigaction action {};
	action.sa_sigaction = on_fault;
	action.sa_flags = SA_SIGINFO;
	sigemptyset(&action.sa_mask);
	sigaction(SIGSEGV, &action, nullptr);
	sigaction(SIGBUS, &action, nullptr);
	int failed = 0;
	const std::pair<const char *, TranslatorOptions> modes[] = {
		{"LDAPR and STLR", {.ordering = MemoryOrdering::rcpc}},
		{"barriers, x87 runs everywhere", {.ordering = MemoryOrdering::barriers, .x87_runs = X87Runs::everywhere}},
		{"plain accesses, no x87 runs", {.ordering = MemoryOrdering::hardware, .x87_runs = X87Runs::none}},
	};
	for (const auto &[name, options] : modes) {
		memory_fault::Report report;
		Range range(argc > 4 ? 0x7000000000 : 0);
		JitCodeCache cache(64 << 20);
		Runtime runtime(range, cache, options);
		const uint64_t base = reinterpret_cast<uint64_t>(range.data());
		memory_fault::Ground ground{runtime, runtime.main_thread(), base, range.data(), host::page_size(), protect, true};
		active = &ground;
		memory_fault::Checker checker(ground, report, accesses);
		std::FILE *const cases = argc > 4 ? std::fopen(argv[4], "w") : nullptr;
		if (cases) {
			checker.write_cases(cases);
		} else if (argc > 4) {
			std::perror(argv[4]);
			return 2;
		}
		memory_fault::check_origins(lines, options, report);
		memory_fault::corpus_cases(ground, checker, report, lines);
		memory_fault::aligned_cases(ground, checker, report);
		memory_fault::raised_cases(ground, checker, report, lines, cases);
		memory_fault::string_cases(ground, checker, report, lines);
		memory_fault::stack_cases(ground, checker, report);
		if (cases) {
			if (std::ferror(cases) | std::fclose(cases)) {
				std::fprintf(stderr, "cannot write %s\n", argv[4]);
				return 2;
			}
			return report.print(name);
		}
		memory_fault::check_dropped(ground, checker, report);
		memory_fault::check_other_code(ground, report);
		check_contended(ground, checker, report);
		failed |= report.print(name);
		failed |= check_loaded(range, runtime, ground, lines, accesses, options, name);
		active = nullptr;
		// Threads do not depend on the ordering.
		if (options.ordering == MemoryOrdering::rcpc)
			failed |= check_several(report, lines, accesses, options, name);
	}
	return failed;
}
