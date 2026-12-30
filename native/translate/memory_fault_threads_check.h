#pragma once

// Guest memory accesses that fault on several guest threads of one runtime at once, shared by memory_fault_test and
// hvf_memory_fault_test. Three parts, each on every thread together:
//   The cases of memory_fault_check.h, on pages, in code and from registers of the thread's own, while the others translate and fault.
//   One block for all, each thread's operands on pages of its own, and each time every thread that faults waits with its fault taken
//   until all the others have theirs: what one leaves where another looks is then found every time.
//   The same block without waiting, while the threads drop its translation again and again and run split locks, which stop the others.
// In the last two a run must end as it did when the thread ran it alone, and that must be the fault the case is made for.

#include "memory_fault_check.h"

#include <array>
#include <atomic>
#include <barrier>
#include <exception>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <utility>

namespace raven::translate::memory_fault {

constexpr unsigned thread_count = 4;

// The runner of a runtime's first guest thread, which must not run: the cases are the other threads'.
class Nobody final : public CodeRunner {
public:
	explicit Nobody(bool restores_fpcr) : restores_fpcr(restores_fpcr) {}
	uint32_t enter(uint64_t, uint64_t, uint64_t) override { throw std::logic_error("the first guest thread runs"); }
	bool restores_host_fpcr() const override { return restores_fpcr; }

private:
	const bool restores_fpcr;
};

// A guest thread for the life of a scope: gone before its runner, also when a case throws.
struct Added {
	Runtime &runtime;
	Runtime::Thread &thread;
	Added(Runtime &runtime, CodeRunner &runner) : runtime(runtime), thread(runtime.add_thread(&runner)) {}
	~Added() { runtime.remove_thread(thread); }
	Added(const Added &) = delete;
	Added &operator=(const Added &) = delete;
};

// Runs body on a host thread's own guest thread of the runtime, with its Ground; index says which, and report is that thread's.
using OnThread = std::function<void(unsigned index, Report &report, const std::function<void(Ground &)> &body)>;

// What the block's instructions do to the thread that aims one of them at no good address.
struct SharedFault {
	const char *text;
	std::vector<uint8_t> code;
	// The register its address comes from, and where that points otherwise: this far before the operands' boundary, or the stacks'.
	uint8_t base = no_register;
	uint64_t before = 0;
	enum class Aim : uint8_t { nowhere, unreadable, read_only, misaligned, not_canonical } aim = Aim::nowhere;
	// Of a page fault.
	bool write = false;
	std::optional<FaultKind> raises = std::nullopt;
};

inline std::vector<SharedFault> shared_faults()
{
	using Aim = SharedFault::Aim;
	return {
		{"add rax, rcx", {0x48, 0x01, 0xc8}},
		{"mov rbx, [r8]", {0x49, 0x8b, 0x18}, r8, 512, Aim::unreadable},
		// CF is the inverse of C from here on, and adc reads it.
		{"sub rcx, rbx", {0x48, 0x29, 0xd9}},
		{"mov [r9], rax", {0x49, 0x89, 0x01}, r9, 448, Aim::read_only, true},
		{"adc [r10], rdx", {0x49, 0x11, 0x12}, r10, 384, Aim::unreadable, true},
		{"movups xmm1, [r11]", {0x41, 0x0f, 0x10, 0x0b}, r11, 320, Aim::not_canonical, false, FaultKind::general_protection},
		{"fadd qword ptr [r12]", {0x41, 0xdc, 0x04, 0x24}, r12, 256, Aim::unreadable},
		{"fmul qword ptr [r13]", {0x41, 0xdc, 0x4d, 0x00}, r13, 192, Aim::unreadable},
		{"fld tbyte ptr [r14]", {0x41, 0xdb, 0x2e}, r14, 128, Aim::unreadable},
		{"movaps [r15], xmm1", {0x41, 0x0f, 0x29, 0x0f}, r15, 64, Aim::misaligned, false, FaultKind::general_protection},
		{"mov rsi, [rsp]", {0x48, 0x8b, 0x34, 0x24}, rsp, 256, Aim::not_canonical, false, FaultKind::stack},
	};
}

// One thread's runs of the block at address, with registers and memory of its own: another thread's would show.
class SharedBlock {
public:
	SharedBlock(Ground &ground, Checker &checker, Report &report, unsigned index, uint64_t address)
		: ground(ground), checker(checker), report(report), index(index), address(address), good(checker.initial())
	{
		// Numbers a double holds, for the fast form of an x87 run.
		for (auto &value : good.x87.st)
			value[0] &= ~uint64_t(0x7ff);
		const double doubles[] = {1.5 + index, -0.75 - index};
		std::memcpy(&checker.contents()[window - 256], &doubles[0], 8);
		std::memcpy(&checker.contents()[window - 192], &doubles[1], 8);
		for (const SharedFault &fault : faults)
			if (fault.base != no_register)
				good.gpr[fault.base] = (fault.base == rsp ? ground.stacks() : ground.operands()) - fault.before;
	}

	static std::vector<uint8_t> code()
	{
		std::vector<uint8_t> all;
		for (const SharedFault &fault : shared_faults())
			all.insert(all.end(), fault.code.begin(), fault.code.end());
		return Checker::ended(all);
	}
	size_t size() const { return faults.size(); }
	const Guest &registers() const { return good; }

	// What the later runs must end as: runs the block with each instruction's address bad in turn, while no other thread runs.
	void run_alone()
	{
		for (size_t bad = 0; bad < faults.size(); ++bad) {
			const SharedFault &fault = faults[bad];
			alone.push_back(run_block(bad));
			const Outcome &end = alone.back().fault;
			if (bad)
				compare(bad, alone.back().end, alone.front().end, "alone, after the fault");
			if (fault.base == no_register)
				continue;
			const ExitReason reason = fault.raises ? ExitReason::fault : ExitReason::memory_fault;
			const uint64_t info = fault.raises ? uint64_t(*fault.raises) : bad_address(fault);
			if (end.result.reason != reason || end.result.value != place(bad) || end.info != info || end.result.write != fault.write)
				report.fail(fault.text, "alone it ended with exit " + std::to_string(static_cast<unsigned>(end.result.reason)) + " at " +
					number(end.result.value - address) + " and " + number(end.info));
		}
	}
	// The same again; before_end is called between the fault and what is left of the block.
	void run(size_t bad, const char *when, const std::function<void()> &before_end = nullptr)
	{
		++report.runs;
		const Ended ended = run_block(bad, before_end);
		compare(bad, ended.fault, alone[bad].fault, when);
		compare(bad, ended.end, alone[bad].end, when);
	}

private:
	// How the run with a bad address ended, and then one from there with a good one: the same when there was none.
	struct Ended {
		Outcome fault, end;
	};

	uint64_t place(size_t instruction) const
	{
		uint64_t at = address;
		for (size_t i = 0; i < instruction; ++i)
			at += faults[i].code.size();
		return at;
	}
	uint64_t bad_address(const SharedFault &fault) const
	{
		const uint64_t mine = 64 + 16 * index;
		switch (fault.aim) {
		case SharedFault::Aim::unreadable: return ground.operands() + mine;
		case SharedFault::Aim::read_only: return ground.stacks() + mine;
		case SharedFault::Aim::not_canonical: return canonical_end + mine;
		case SharedFault::Aim::misaligned: return good.gpr[fault.base] + 8;
		case SharedFault::Aim::nowhere: break;
		}
		return 0;
	}
	Ended run_block(size_t bad, const std::function<void()> &before_end = nullptr)
	{
		const uint8_t base = faults[bad].base;
		Guest guest = good;
		if (base != no_register)
			guest.gpr[base] = bad_address(faults[bad]);
		// The pages before the boundaries: those after them stay protected.
		std::memcpy(ground.at(ground.operands() - window), checker.contents().data(), window);
		std::memcpy(ground.at(ground.stacks() - window), checker.contents().data() + 2 * window, window);
		Ended ended;
		ended.fault = run_from(address, guest);
		if (before_end)
			before_end();
		// From anywhere else what is left might not end: compare reports it.
		if (base == no_register || ended.fault.result.value != place(bad)) {
			ended.end = ended.fault;
			return ended;
		}
		guest = ended.fault.guest;
		guest.gpr[base] = good.gpr[base];
		ended.end = run_from(ended.fault.result.value, guest);
		return ended;
	}
	Outcome run_from(uint64_t rip, const Guest &guest)
	{
		Outcome outcome = checker.run(rip, guest);
		outcome.memory = checker.contents();
		std::memcpy(outcome.memory.data(), ground.at(ground.operands() - window), window);
		std::memcpy(outcome.memory.data() + 2 * window, ground.at(ground.stacks() - window), window);
		return outcome;
	}
	void compare(size_t bad, const Outcome &got, const Outcome &expected, const char *when)
	{
		const auto text = [](const Outcome &outcome) {
			const ExitReason reason = outcome.result.reason;
			return "exit " + std::to_string(static_cast<unsigned>(reason)) + " at " + number(outcome.result.value) +
				(reason == ExitReason::memory_fault || reason == ExitReason::fault ? " with " + number(outcome.info) : "") +
				(outcome.result.write ? ", a write" : "");
		};
		std::string problem = text(got) + ", not " + text(expected);
		if (text(got) == text(expected))
			problem = difference(got.guest, expected.guest, true);
		if (problem.empty())
			problem = difference(got.memory, expected.memory);
		if (!problem.empty())
			report.fail(faults[bad].text, "thread " + std::to_string(index) + ", " + when + ": " + problem);
	}

	Ground &ground;
	Checker &checker;
	Report &report;
	const unsigned index;
	const uint64_t address;
	const std::vector<SharedFault> faults = shared_faults();
	Guest good;
	std::vector<Ended> alone;
};

// alone: what one guest thread did in the cases of memory_fault_check.h, by itself.
inline int check_threads(const std::string &name, const Report &alone, const std::vector<Line> &lines, const Accesses &accesses,
	const OnThread &on_thread)
{
	constexpr unsigned together = 3000, storm = 20000;
	std::barrier meet(thread_count);
	std::atomic<uint64_t> shared{0};
	std::atomic<size_t> restarts{0}, dropped{0};
	std::array<Report, thread_count> reports;
	const auto run = [&](unsigned index, Ground &ground) {
		Report &report = reports[index];
		Checker checker(ground, report, accesses, 20261224 + index);
		const std::function<void()> parts[] = {
			[&] { corpus_cases(ground, checker, report, lines); },
			[&] { aligned_cases(ground, checker, report); },
			[&] { raised_cases(ground, checker, report, lines, false); },
			[&] { string_cases(ground, checker, report, lines); },
			[&] { stack_cases(ground, checker, report); },
			[&] { check_dropped(ground, checker, report); },
			[&] { check_other_code(ground, report); },
		};
		meet.arrive_and_wait();
		for (size_t part = 0; part < std::size(parts); ++part)
			parts[(part + index) % std::size(parts)]();
		// Not the page faults: they are fewer or more with the random bits of a mask.
		if (report.shapes != alone.shapes || report.refused != alone.refused)
			report.fail("all cases", std::to_string(report.shapes) + " shapes and " + std::to_string(report.refused) + " #GP or #SS, not " +
				std::to_string(alone.shapes) + " and " + std::to_string(alone.refused));

		if (index == 0)
			shared = ground.add(SharedBlock::code());
		// lock add [r8], rax. Here because translating the shared block reads the code after it too.
		const uint64_t split = ground.add(Checker::ended({0xf0, 0x49, 0x01, 0x00}));
		ground.protect(ground.page_at(1), Protection::none);
		ground.protect(ground.page_at(3), Protection::read);
		meet.arrive_and_wait();
		SharedBlock block(ground, checker, report, index, shared);
		for (unsigned turn = 0; turn < thread_count; ++turn) {
			if (turn == index)
				block.run_alone();
			meet.arrive_and_wait();
		}

		bool met = false;
		const auto wait_once = [&] {
			if (!std::exchange(met, true))
				meet.arrive_and_wait();
		};
		ground.after_fault = [&](const HostRegisters &registers) {
			// An x87 run that starts again faults again.
			if (registers.pc != ground.thread.state().exit_trampoline)
				++restarts;
			else
				wait_once();
		};
		for (unsigned round = 0; round < together; ++round) {
			met = false;
			// Every two instructions, and the same one, on every two threads.
			block.run((round + index * (1 + round / block.size())) % block.size(), "together", wait_once);
		}
		ground.after_fault = nullptr;
		meet.arrive_and_wait();

		// Across 16 bytes: the runtime does it while no other thread runs.
		Guest guest = block.registers();
		guest.gpr[r8] = ground.operands() - 516;
		std::mt19937_64 random(index);
		for (unsigned round = 0; round < storm; ++round) {
			block.run(random() % block.size(), "while its block is dropped");
			if (round % 8 == index) {
				uint64_t before = 0, after = 0;
				std::memcpy(&before, ground.at(guest.gpr[r8]), 8);
				const Outcome outcome = checker.run(split, guest);
				std::memcpy(&after, ground.at(guest.gpr[r8]), 8);
				if (outcome.result.reason != ExitReason::breakpoint || after != before + guest.gpr[rax])
					report.fail("lock add", "thread " + std::to_string(index) + " left " + number(after) + ", not " +
						number(before + guest.gpr[rax]));
			}
			if (round % 16 == 4 * index && ground.runtime.translated_code(shared)) {
				ground.runtime.code_written(shared);
				++dropped;
			}
		}
		ground.protect(ground.page_at(1), Protection::read_write);
		ground.protect(ground.page_at(3), Protection::read_write);
	};
	std::vector<std::thread> threads;
	for (unsigned index = 0; index < thread_count; ++index)
		threads.emplace_back([&, index] {
			try {
				on_thread(index, reports[index], [&](Ground &ground) { run(index, ground); });
			} catch (const std::exception &error) {
				reports[index].fail("thread " + std::to_string(index), error.what());
				meet.arrive_and_drop();
			}
		});
	for (std::thread &thread : threads)
		thread.join();
	int failed = 0;
	for (unsigned index = 0; index < thread_count; ++index)
		failed |= reports[index].print((name + ", thread " + std::to_string(index) + " of " + std::to_string(thread_count)).c_str());
	std::printf("%s: the shared block was dropped %zu times, %zu x87 runs started again\n", name.c_str(), dropped.load(), restarts.load());
	if (!dropped || !restarts) {
		std::fprintf(stderr, "FAIL: %s: the shared block was never dropped, or no x87 run started again\n", name.c_str());
		return 1;
	}
	return failed;
}

}
