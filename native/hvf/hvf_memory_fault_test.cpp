// Faults of guest memory accesses in a vCPU (native/translate/memory_fault_check.h): the vCPU hands them to the runtime, which ends the
// run at the x64 instruction, and the same vCPU runs the next case. Every case runs twice: with its pages protected at stage 2, where the
// exit comes straight from EL0, and at stage 1, as memory without access or never mapped is, where it comes through the guest kernel.
#include "memory_fault_check.h"
#include "runtime.h"
#include "vcpu.h"
#include "vm.h"
#include "vm_process.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>

using namespace raven;
using namespace raven::translate;
using memory_fault::Guest;
using memory_fault::Outcome;

namespace {

// The range in guest memory, its x64 code read by the translator alone.
class Range final : public GuestMemory {
public:
	explicit Range(hvf::Vm &vm) : vm(vm), base(vm.map_anywhere(memory_fault::Ground::size(hvf::Vm::page_size), hvf::Access::read_write)) {}
	std::span<const uint8_t> code(uint64_t address) const override
	{
		if (address < base || address >= base + memory_fault::Ground::code_size)
			return {};
		return {vm.host(base) + (address - base), static_cast<size_t>(base + memory_fault::Ground::code_size - address)};
	}
	bool is_native(uint64_t) const override { return false; }
	void write(uint64_t address, const void *from, size_t size) override { vm.write(address, from, size); }
	void read(uint64_t address, void *into, size_t size) const override { vm.read(address, into, size); }
	void watch_code(uint64_t, size_t, bool) override {}
	size_t watch_granule() const override { return hvf::Vm::page_size; }

private:
	hvf::Vm &vm;

public:
	const uint64_t base;
};

// Addresses nothing was ever mapped at, and image code, each after instructions that leave the carry flag in one form or the other.
void check_unmapped(memory_fault::Ground &ground, memory_fault::Checker &checker, hvf::Vm &vm, memory_fault::Report &report)
{
	const uint64_t unmapped = uint64_t(0x60) << 32, constant = uint64_t(0x61) << 32;
	vm.map(constant, hvf::Vm::page_size, hvf::Access::read_execute);
	struct Case {
		const char *text;
		std::vector<uint8_t> code;
		uint64_t address;
		bool write;
	};
	const Case cases[] = {
		{"mov rax, qword ptr [r9], not mapped", {0x49, 0x8b, 0x01}, unmapped + 0x123, false},
		{"mov qword ptr [r9], rax, not mapped", {0x49, 0x89, 0x01}, unmapped + 0x120, true},
		{"fadd qword ptr [r9], not mapped", {0x41, 0xdc, 0x01}, unmapped + 0x120, false},
		{"mov qword ptr [r9], rax, not writable", {0x49, 0x89, 0x01}, constant + 0x120, true},
		{"adc qword ptr [r9], rax, not writable", {0x49, 0x11, 0x01}, constant + 0x120, true},
	};
	for (const Case &item : cases)
		for (unsigned kind = 0; kind < 3; ++kind) {
			++report.runs;
			Guest guest = checker.initial();
			guest.gpr[r9] = item.address;
			const Outcome before = checker.run(ground.add(checker.ended(memory_fault::beginning(kind, r10, ground.next(), ground.data()))), guest);
			std::vector<uint8_t> code = memory_fault::beginning(kind, r10, ground.next(), ground.data());
			const uint64_t at = ground.next() + code.size();
			code.insert(code.end(), item.code.begin(), item.code.end());
			const Outcome outcome = checker.run(ground.add(checker.ended(code)), guest);
			if (outcome.result.reason != ExitReason::memory_fault || outcome.result.value != at ||
				ground.runtime.state().exit_info != item.address)
				report.fail(item.text, "it ended with exit " + std::to_string(static_cast<unsigned>(outcome.result.reason)) + " at " +
					memory_fault::number(outcome.result.value) + ", not at " + memory_fault::number(at));
			else if (outcome.result.write != item.write)
				report.fail(item.text, item.write ? "the fault is a read, not a write" : "the fault is a write, not a read");
			// adc reads CF alone: the other flags before it need not be there.
			else if (const std::string problem = memory_fault::difference(outcome.guest, before.guest, item.code[1] != 0x11);
				!problem.empty())
				report.fail(item.text, "at the fault " + problem);
			++report.faults;
		}
}

}

int main(int argc, char **argv)
{
	if (argc != 3) {
		std::fprintf(stderr, "usage: hvf_memory_fault_test CORPUS ACCESSES\n");
		return 2;
	}
	const std::vector<memory_fault::Line> lines = memory_fault::instructions(argv[1], 1);
	const memory_fault::Accesses accesses = memory_fault::read_accesses(argv[2]);
	if (lines.empty()) {
		std::fprintf(stderr, "no instructions in %s\n", argv[1]);
		return 2;
	}
	int failed = 0;
	try {
		hvf::Vm vm(512 << 20);
		for (const unsigned stage : {2u, 1u}) {
			memory_fault::Report report;
			Range range(vm);
			TranslatorOptions options;
			options.ordering = MemoryOrdering::hardware;
			options.x87_runs = X87Runs::everywhere;
			hvf::VmCodeCache cache(vm, 64 << 20, 1 << 20);
			hvf::Vcpu vcpu(vm, true);
			Runtime runtime(range, cache, options, &vcpu);
			const auto at_stage_2 = [&](uint64_t address, hv_memory_flags_t access) {
				if (hv_vm_protect(vm.physical(address), hvf::Vm::page_size, access) != HV_SUCCESS)
					throw std::runtime_error("hv_vm_protect failed");
			};
			memory_fault::Ground ground{runtime, range.base, vm.host(range.base), hvf::Vm::page_size,
				[&](uint64_t address, memory_fault::Protection protection) {
					const bool none = protection == memory_fault::Protection::none, read = protection == memory_fault::Protection::read;
					if (stage == 2)
						return at_stage_2(address, none ? 0 : read ? HV_MEMORY_READ : HV_MEMORY_READ | HV_MEMORY_WRITE);
					vm.set_access(address, hvf::Vm::page_size,
						none ? hvf::Access::none : read ? hvf::Access::read_execute : hvf::Access::read_write);
					// set_access leaves the vCPU's TLB alone. A change at stage 2 takes the page out of it; if it did not, the cases below
					// would not fault, or fault with every page accessible.
					at_stage_2(address, 0);
					at_stage_2(address, HV_MEMORY_READ | HV_MEMORY_WRITE);
				}, false};
			// Stage 2 is not asked about an address that stage 1 does not map: that fault is the guest kernel's too.
			size_t through_kernel = 0, not_mapped = 0;
			vcpu.on_fault = [&](HostRegisters &registers, uint64_t address, bool write) {
				through_kernel += vcpu.reg(HV_REG_PC) != registers.pc;
				not_mapped += address - range.base >= memory_fault::Ground::size(hvf::Vm::page_size);
				return ground.fault(registers, address, write);
			};
			memory_fault::Checker checker(ground, report, accesses);
			if (stage == 1)
				check_unmapped(ground, checker, vm, report);
			memory_fault::corpus_cases(ground, checker, report, lines);
			memory_fault::aligned_cases(ground, checker, report);
			memory_fault::raised_cases(ground, checker, report, lines, false);
			memory_fault::string_cases(ground, checker, report, lines);
			memory_fault::stack_cases(ground, checker, report);
			memory_fault::check_dropped(ground, checker, report);
			memory_fault::check_other_code(ground, report);
			if (through_kernel != (stage == 1 ? ground.faults : not_mapped))
				report.fail("stage " + std::to_string(stage), std::to_string(through_kernel) + " faults came through the guest kernel");
			failed |= report.print(stage == 1 ? "vCPU, stage 1" : "vCPU, stage 2");
		}
	} catch (const std::exception &error) {
		std::fprintf(stderr, "FAIL: %s\n", error.what());
		return 1;
	}
	return failed;
}
