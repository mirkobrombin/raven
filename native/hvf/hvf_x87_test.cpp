// The x87 oracle's cases (native/translate/x87.py) translated and run at EL0 in a vCPU: they must leave what x86 left, as they do in
// this process (x87_test). The code, the buffer and the stack are guest memory, and so is the x87 core the translated code calls. An
// x87 instruction on an unmapped address must fault in the guest, at that address, with the x87 state as it was.
#include "runtime.h"
#include "vcpu.h"
#include "vm.h"
#include "vm_process.h"
#include "x87_check.h"
#include "x87_run_check.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>

using namespace raven;

namespace {

// The cases' x64 code in guest memory; nothing runs it but the translator, which reads it through the host alias.
class Snippets final : public translate::GuestMemory {
public:
	explicit Snippets(hvf::Vm &vm) : vm(vm), base(vm.map_anywhere(size, hvf::Access::read_write)), alias(vm.host(base)) {}
	uint64_t add(const std::vector<uint8_t> &code)
	{
		const uint64_t address = base + used;
		std::memcpy(alias + used, code.data(), code.size());
		used += (code.size() + 15) & ~size_t(15);
		return address;
	}
	std::span<const uint8_t> code(uint64_t address) const override
	{
		if (address < base || address >= base + used)
			return {};
		return {alias + (address - base), static_cast<size_t>(base + used - address)};
	}
	bool is_native(uint64_t) const override { return false; }
	void write(uint64_t address, const void *from, size_t bytes) override { vm.write(address, from, bytes); }
	void read(uint64_t address, void *into, size_t bytes) const override { vm.read(address, into, bytes); }
	void watch_code(uint64_t, size_t, bool) override {}
	size_t watch_granule() const override { return hvf::Vm::page_size; }

private:
	static constexpr size_t size = 4 << 20;
	hvf::Vm &vm;
	uint64_t base;
	uint8_t *alias;
	size_t used = 0;
};

}

int main(int argc, char **argv)
{
	if (argc != 3) {
		std::fprintf(stderr, "usage: hvf_x87_test ORACLE_RESULTS SILICON_RESULTS\n");
		return 2;
	}
	std::vector<translate::x87_oracle::Case> cases = translate::x87_oracle::read_cases(argv[1]);
	if (cases.empty()) {
		std::fprintf(stderr, "cannot read %s\n", argv[1]);
		return 2;
	}
	if (translate::x87_oracle::apply_silicon(cases, argv[2]) < 0) {
		std::fprintf(stderr, "%s does not match the cases in %s\n", argv[2], argv[1]);
		return 2;
	}
	size_t run = 0, failures = 0;
	// Without the fast form of x87 runs, with it as programs get it, and with it wherever there can be one.
	for (const translate::X87Runs runs_of_x87 : {translate::X87Runs::none, translate::X87Runs::paying, translate::X87Runs::everywhere}) try {
		translate::x87_oracle::Report report;
		const char *const name = runs_of_x87 == translate::X87Runs::none ? "vCPU" :
			runs_of_x87 == translate::X87Runs::paying ? "vCPU, runs" : "vCPU, runs everywhere";
		hvf::Vm vm(256 << 20);
		Snippets memory(vm);
		const uint64_t buffer = vm.map_anywhere(hvf::Vm::page_size, hvf::Access::read_write);
		uint8_t *buffer_alias = vm.host(buffer);
		const uint64_t stack = vm.map_anywhere(64 << 10, hvf::Access::read_write);
		translate::TranslatorOptions options;
		options.ordering = translate::MemoryOrdering::hardware;
		options.x87_runs = runs_of_x87;
		hvf::VmCodeCache cache(vm, 64 << 20, 1 << 20);
		hvf::Vcpu vcpu(vm, true);
		translate::Runtime runtime(memory, cache, options, &vcpu);
		for (const translate::x87_oracle::Case &item : cases) {
			if (!translate::x87_oracle::runs(item)) {
				report.skip(item);
				continue;
			}
			const uint64_t address = memory.add(item.code);
			translate::CpuState &state = runtime.state();
			translate::x87_oracle::load(state, item.input);
			std::memcpy(buffer_alias, item.input.buffer, sizeof item.input.buffer);
			state.gpr[translate::rsp] = stack + (64 << 10);
			state.gpr[translate::r15] = buffer;
			const uint64_t runs = runtime.stats().runs - runtime.stats().lookup_misses;
			const translate::RunResult result = runtime.call(address);
			const uint64_t entered = runtime.stats().runs - runtime.stats().lookup_misses - runs;
			std::string problem;
			if (item.output.signal) {
				// SIGFPE is #MF: the runtime stops at an instruction of the case with a fault.
				if (item.output.signal == 8 ? result.reason != translate::ExitReason::fault || result.value < address ||
						result.value >= address + item.code.size() || state.exit_info != uint64_t(translate::FaultKind::x87)
											: result.reason == translate::ExitReason::returned)
					problem = "exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", x86 raised signal " +
						std::to_string(item.output.signal);
			} else if (result.reason != translate::ExitReason::returned)
				problem = "did not return (exit " + std::to_string(static_cast<unsigned>(result.reason)) + ")";
			else
				problem = translate::x87_oracle::compare(item, state, buffer_alias);
			if (problem.empty() && !item.output.signal && entered > 1)
				problem = "entered translated code " + std::to_string(entered) + " times";
			report.add(item, problem);
		}
		const auto add = [&](const std::vector<uint8_t> &code) { return memory.add(code); };
		std::vector<std::string> problems = translate::x87_oracle::check_in_guest(runtime, add, stack + (64 << 10), buffer, buffer_alias);
		for (std::string &problem : translate::x87_oracle::check_rounding(runtime, add, stack + (64 << 10)))
			problems.push_back(std::move(problem));
		for (std::string &problem : translate::x87_oracle::check_top(runtime, add, stack + (64 << 10), buffer, buffer_alias))
			problems.push_back(std::move(problem));
		if (runs_of_x87 == translate::X87Runs::none) {
			for (std::string &problem : translate::x87_oracle::check_core_calls(runtime, cache, add, stack + (64 << 10), buffer, buffer_alias))
				problems.push_back(std::move(problem));
			for (std::string &problem : translate::x87_oracle::check_regions(runtime, cache, add, stack + (64 << 10), buffer, buffer_alias))
				problems.push_back(std::move(problem));
		} else
			for (std::string &problem : translate::x87_oracle::check_run_forms(runtime, cache, add, stack + (64 << 10), buffer, buffer_alias))
				problems.push_back(std::move(problem));
		translate::x87_oracle::RunTotals totals;
		for (std::string &problem :
			translate::x87_oracle::check_random_runs(runtime, cache, add, stack + (64 << 10), buffer, buffer_alias, 1, 5000, totals))
			problems.push_back(std::move(problem));
		std::printf("%s: %s\n", name,
			translate::x87_oracle::describe(totals, runs_of_x87 != translate::X87Runs::none, problems).c_str());
		for (const std::string &problem : problems) {
			std::fprintf(stderr, "FAIL: %s\n", problem.c_str());
			++report.failures;
		}
		report.print(name);
		run += cases.size() - report.skipped;
		failures += report.failures;
	} catch (const std::exception &error) {
		std::fprintf(stderr, "FAIL: %s\n", error.what());
		return 1;
	}
	struct Fault {
		const char *text;
		std::vector<uint8_t> code;
	};
	for (const Fault &fault : {Fault{"fld qword ptr [rax]", {0xdd, 0x00, 0xc3}}, Fault{"fstp tbyte ptr [rax]", {0xdb, 0x38, 0xc3}},
			 Fault{"fistp word ptr [rax]", {0xdf, 0x18, 0xc3}},
			 // In a run, which writes nothing before its end.
			 Fault{"fadd st, st; fmul qword ptr [rax]", {0xd8, 0xc0, 0xdc, 0x08, 0xc3}},
			 Fault{"fadd st, st; fstp qword ptr [rax]", {0xd8, 0xc0, 0xdd, 0x18, 0xc3}}}) {
		std::string outcome = "returned";
		constexpr uint64_t unmapped = 0x6012345678;
		char expected[40];
		std::snprintf(expected, sizeof expected, "FAR_EL1 %#llx", static_cast<unsigned long long>(unmapped));
		try {
			hvf::Vm vm(64 << 20);
			Snippets memory(vm);
			translate::TranslatorOptions options;
			options.ordering = translate::MemoryOrdering::hardware;
			hvf::VmCodeCache cache(vm, 16 << 20, 1 << 20);
			hvf::Vcpu vcpu(vm, true);
			translate::Runtime runtime(memory, cache, options, &vcpu);
			translate::CpuState &state = runtime.state();
			state.gpr[translate::rsp] = vm.map_anywhere(64 << 10, hvf::Access::read_write) + (64 << 10);
			state.gpr[translate::rax] = unmapped;
			state.x87.fsw = 7 << 11;
			state.x87.top = 7;
			state.x87.ftw = 0x80;
			state.x87.st[7][0] = 0xa000000000000000;
			state.x87.st[7][1] = 0x4001;
			const translate::X87State before = state.x87;
			try {
				runtime.call(memory.add(fault.code));
			} catch (const std::exception &error) {
				outcome = error.what();
			}
			if (outcome.find("guest exception") == std::string::npos || outcome.find(expected) == std::string::npos ||
				std::memcmp(&state.x87, &before, sizeof before) != 0) {
				std::fprintf(stderr, "FAIL: %s at an unmapped address: %s\n", fault.text, outcome.c_str());
				++failures;
			}
		} catch (const std::exception &error) {
			std::fprintf(stderr, "FAIL: %s\n", error.what());
			return 1;
		}
	}
	// An unmasked exception stops the program at the next waiting instruction, before that one looks at its operand, here at an unmapped
	// address.
	struct Unmasked {
		const char *text;
		uint16_t fcw;
		uint64_t significand;
		uint16_t exponent;
		// fadd st, st or fmul st, st.
		uint8_t modrm;
	};
	for (const Unmasked &item : {Unmasked{"#D: fadd st, st of a denormal", 0x37d, 1, 0, 0xc0},
			 Unmasked{"#I: fadd st, st of a signaling NaN", 0x37e, 0xa000000000000000, 0x7fff, 0xc0},
			 Unmasked{"#O: fmul st, st of 2^0x3000", 0x377, 0x8000000000000000, 0x6fff, 0xc8},
			 Unmasked{"#U: fmul st, st of 2^-0x3000", 0x36f, 0x8000000000000000, 0x0fff, 0xc8},
			 Unmasked{"#P: fmul st, st of 1 + 2^-63", 0x35f, 0x8000000000000001, 0x3fff, 0xc8}}) {
		std::string outcome;
		try {
			hvf::Vm vm(64 << 20);
			Snippets memory(vm);
			translate::TranslatorOptions options;
			options.ordering = translate::MemoryOrdering::hardware;
			hvf::VmCodeCache cache(vm, 16 << 20, 1 << 20);
			hvf::Vcpu vcpu(vm, true);
			translate::Runtime runtime(memory, cache, options, &vcpu);
			translate::CpuState &state = runtime.state();
			state.gpr[translate::rsp] = vm.map_anywhere(64 << 10, hvf::Access::read_write) + (64 << 10);
			state.gpr[translate::rax] = 0x6012345678;
			state.x87.fcw = item.fcw;
			state.x87.ftw = 1;
			state.x87.st[0][0] = item.significand;
			state.x87.st[0][1] = item.exponent;
			// fadd qword [rax]; ret
			const uint64_t code = memory.add({0xd8, item.modrm, 0xdc, 0x00, 0xc3});
			const translate::RunResult result = runtime.call(code);
			if (result.reason != translate::ExitReason::fault || result.value != code + 2 ||
				state.exit_info != uint64_t(translate::FaultKind::x87))
				outcome = "exit " + std::to_string(static_cast<unsigned>(result.reason));
		} catch (const std::exception &error) {
			outcome = error.what();
		}
		if (!outcome.empty()) {
			std::fprintf(stderr, "FAIL: %s, then fadd qword ptr [rax] at an unmapped address: %s, not #MF\n", item.text, outcome.c_str());
			++failures;
		}
	}
	std::printf("%zu cases run, %zu failures\n", run, failures);
	return failures == 0 ? 0 : 1;
}
