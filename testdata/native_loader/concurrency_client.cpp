// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What programs see of the Concurrency Runtime: locks, events, groups of tasks, cancelling, containers, agents and schedulers. Each line says
// what happened; concurrency_lines.inc holds what the same program says with Microsoft's library, and without arguments the lines are compared.

#include <Windows.h>

#include <agents.h>
#include <concrt.h>
#include <concrtrm.h>
#include <concurrent_queue.h>
#include <concurrent_unordered_map.h>
#include <concurrent_vector.h>
#include <ppl.h>
#include <ppltasks.h>

#include <stdarg.h>
#include <stdio.h>

#include <atomic>
#include <numeric>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

#undef Yield

using namespace concurrency;

namespace {

const char *const expected[] = {
#include "concurrency_lines.inc"
	nullptr};
bool comparing;
size_t lines;
int different;

void say(const char *format, ...)
{
	char line[512];
	va_list arguments;
	va_start(arguments, format);
	vsnprintf(line, sizeof(line), format, arguments);
	va_end(arguments);
	const char *wanted = "nothing";
	if (comparing) {
		if (lines < _countof(expected) - 1)
			wanted = expected[lines];
		++lines;
		if (!strcmp(line, wanted))
			return;
		++different;
		printf("FAIL line %u, not \"%s\": ", static_cast<unsigned>(lines), wanted);
	}
	puts(line);
	fflush(stdout);
}

template <class Function>
void attempt(const char *name, Function function)
{
	try {
		function();
		say("%s: done", name);
	} catch (const scheduler_resource_allocation_error &error) {
		say("%s: %s \"%s\" %08lx", name, typeid(error).name(), error.what(), error.get_error_code());
	} catch (const std::exception &error) {
		say("%s: %s \"%s\"", name, typeid(error).name(), error.what());
	} catch (int number) {
		say("%s: number %d", name, number);
	}
}

void locks()
{
	critical_section section;
	section.lock();
	say("section: again %d", section.try_lock());
	attempt("section locked twice", [&] { section.lock(); });
	attempt("section locked twice for a time", [&] { say("for a time %d", section.try_lock_for(10)); });
	say("section itself %d", &section.native_handle() == &section);
	std::atomic<int> order{0};
	task_group tasks;
	int inside = 0;
	for (int each = 0; each < 4; ++each)
		tasks.run([&] {
			critical_section::scoped_lock hold(section);
			++inside;
			++order;
		});
	say("section: inside %d", inside);
	section.unlock();
	tasks.wait();
	say("section: %d", inside);

	reader_writer_lock shared;
	shared.lock_read();
	say("shared: read %d write %d", shared.try_lock_read(), shared.try_lock());
	shared.unlock();
	shared.unlock();
	say("shared: write %d", shared.try_lock());
	say("shared: read %d write %d", shared.try_lock_read(), shared.try_lock());
	attempt("shared written twice", [&] { shared.lock(); });
	attempt("shared read while written", [&] { shared.lock_read(); });
	shared.unlock();
	int sum = 0;
	parallel_for(0, 200, [&](int each) {
		if (each % 10) {
			reader_writer_lock::scoped_lock_read hold(shared);
			if (sum < 0)
				order = -1;
		} else {
			reader_writer_lock::scoped_lock hold(shared);
			++sum;
		}
	});
	say("shared: %d", sum);
}

void events()
{
	event one;
	say("event: %x", static_cast<unsigned>(one.wait(20)));
	one.set();
	say("event: %x", static_cast<unsigned>(one.wait(20)));
	say("event: %x", static_cast<unsigned>(one.wait(0)));
	one.reset();
	say("event: %x", static_cast<unsigned>(one.wait(0)));
	event several[3];
	event *all[] = {&several[0], &several[1], &several[2]};
	say("events: any %x", static_cast<unsigned>(event::wait_for_multiple(all, 3, false, 20)));
	several[1].set();
	say("events: any %x", static_cast<unsigned>(event::wait_for_multiple(all, 3, false, 20)));
	say("events: all %x", static_cast<unsigned>(event::wait_for_multiple(all, 3, true, 20)));
	several[0].set();
	several[2].set();
	say("events: any %x", static_cast<unsigned>(event::wait_for_multiple(all, 3, false, 20)));
	say("events: all %x", static_cast<unsigned>(event::wait_for_multiple(all, 3, true, 20)));
	say("events: none %x", static_cast<unsigned>(event::wait_for_multiple(all, 0, true, 20)));
	attempt("events: no list", [&] { event::wait_for_multiple(nullptr, 2, true, 20); });
	event *missing[] = {&several[0], nullptr};
	attempt("events: a missing one", [&] { event::wait_for_multiple(missing, 2, true, 20); });
	event go, ready;
	std::atomic<int> through{0};
	task_group tasks;
	tasks.run([&] {
		ready.set();
		go.wait();
		++through;
	});
	ready.wait();
	say("event: before %d", through.load());
	go.set();
	tasks.wait();
	say("event: after %d", through.load());
}

int fibonacci(int number)
{
	if (number < 2)
		return number;
	int left, right;
	structured_task_group tasks;
	auto first = make_task([&] { left = fibonacci(number - 1); });
	tasks.run(first);
	tasks.run_and_wait([&] { right = fibonacci(number - 2); });
	return left + right;
}

void groups()
{
	task_group tasks;
	std::atomic<int> count{0};
	for (int each = 0; each < 100; ++each)
		tasks.run([&] { ++count; });
	const auto finished = tasks.wait();
	say("group: %d %d", finished, count.load());
	say("group: empty %d canceling %d", tasks.wait(), tasks.is_canceling());
	say("fibonacci: %d", fibonacci(18));
	attempt("group: a task that throws", [&] {
		tasks.run([] { throw std::runtime_error("from a task"); });
		tasks.wait();
	});
	say("group: after it %d canceling %d", tasks.wait(), tasks.is_canceling());
	attempt("group: a number thrown", [&] { tasks.run_and_wait([] { throw 7; }); });
	attempt("structured: a task that throws", [&] {
		structured_task_group own;
		auto first = make_task([] { throw std::logic_error("structured"); });
		own.run(first);
		own.wait();
	});
	attempt("structured: the same task twice", [&] {
		structured_task_group own;
		event decided;
		auto first = make_task([&] { decided.wait(); });
		own.run(first);
		try {
			own.run(first);
		} catch (...) {
			decided.set();
			own.wait();
			throw;
		}
		decided.set();
		own.wait();
	});
	count = 0;
	tasks.cancel();
	say("group: canceling %d", tasks.is_canceling());
	tasks.run([&] { ++count; });
	say("group: canceled %d ran %d canceling %d", tasks.wait(), count.load(), tasks.is_canceling());
	say("group: outside %d", is_current_task_group_canceling());
	const auto status = tasks.run_and_wait([&] {
		say("inside: %d", is_current_task_group_canceling());
		structured_task_group inner;
		tasks.cancel();
		say("inside: %d inner %d", is_current_task_group_canceling(), inner.is_canceling());
		auto first = make_task([&] { ++count; });
		inner.run(first);
		inner.wait();
		say("not left");
	});
	say("group: canceled inside %d ran %d", status, count.load());
	{
		structured_task_group own;
		own.cancel();
		say("structured: canceling %d", own.is_canceling());
		say("structured: %d canceling %d", own.wait(), own.is_canceling());
	}
	cancellation_token_source source;
	{
		task_group own(source.get_token());
		event begun;
		own.run([&] {
			begun.set();
			while (!is_current_task_group_canceling())
				Context::Yield();
			++count;
		});
		begun.wait();
		source.cancel();
		const auto cancelled = own.wait();
		say("token: %d ran %d", cancelled, count.load());
	}
	run_with_cancellation_token([] { say("token: canceling %d", is_current_task_group_canceling()); }, cancellation_token::none());
}

void algorithms()
{
	std::vector<int> numbers(20000);
	std::iota(numbers.begin(), numbers.end(), 0);
	combinable<long long> sums;
	parallel_for_each(numbers.begin(), numbers.end(), [&](int number) { sums.local() += number; });
	say("sum: %lld", sums.combine([](long long left, long long right) { return left + right; }));
	std::atomic<int> count{0};
	parallel_for(0, 1000, 7, [&](int) { ++count; });
	say("steps: %d", count.load());
	parallel_for(0, 1000, [&](int) { ++count; }, static_partitioner());
	parallel_for(0, 1000, [&](int) { ++count; }, simple_partitioner(10));
	affinity_partitioner affinity;
	parallel_for(0, 1000, [&](int) { ++count; }, affinity);
	say("steps: %d", count.load());
	attempt("a step that throws", [&] {
		parallel_for(0, 1000, [&](int each) {
			if (each == 500)
				throw std::out_of_range("step");
		});
	});
	say("reduced: %d", parallel_reduce(numbers.begin(), numbers.begin() + 101, 0));
	std::vector<int> turned(numbers.rbegin(), numbers.rend());
	parallel_sort(turned.begin(), turned.end());
	say("sorted: %d", turned == numbers);
	parallel_radixsort(turned.begin(), turned.end());
	say("sorted: %d", turned == numbers);
	int a = 0, b = 0, c = 0;
	parallel_invoke([&] { a = 1; }, [&] { b = 2; }, [&] { c = 3; });
	say("invoked: %d", a + b + c);
	// Which calls a cancelled task leaves by the exception of the runtime.
	const auto interrupted = [](const char *name, auto call) {
		task_group group;
		std::atomic<int> outcome{0};
		event started;
		group.run([&] {
			started.set();
			while (!is_current_task_group_canceling())
				::Sleep(1);
			try {
				call();
				outcome = 1;
			} catch (...) {
				outcome = 2;
				throw;
			}
		});
		started.wait();
		group.cancel();
		const int ended = group.wait();
		say("%s: %d %d", name, outcome.load(), ended);
	};
	interrupted("yield", [] { Context::Yield(); });
	interrupted("inner yield", [] { details::_Context::_Yield(); });
	interrupted("spin yield", [] { details::_UnderlyingYield(); });
	interrupted("spin", [] {
		details::_SpinWaitBackoffNone spin;
		for (int at = 0; at < 20000; ++at)
			spin._SpinOnce();
	});
	interrupted("spin with yield", [] {
		details::_SpinWaitBackoffNone spin(details::_Context::_Yield);
		for (int at = 0; at < 20000; ++at)
			spin._SpinOnce();
	});
	interrupted("wait", [] { Concurrency::wait(1); });
	interrupted("event", [] { event set; set.set(); set.wait(); });
	interrupted("event with a limit", [] { event unset; unset.wait(10); });
	interrupted("lock", [] { critical_section lock; lock.lock(); lock.unlock(); });
	interrupted("read lock", [] { reader_writer_lock lock; lock.lock_read(); lock.unlock(); });
	interrupted("group without tasks", [] { task_group inner; inner.wait(); });
	interrupted("group", [] { task_group inner; inner.run([] {}); inner.wait(); });
	interrupted("group of its own", [] { structured_task_group inner; auto task = make_task([] {}); inner.run_and_wait(task); });
	interrupted("start", [] { task_group inner; inner.run([] {}); try { inner.wait(); } catch (...) {} });
	interrupted("group asked", [] { task_group inner; inner.is_canceling(); });
	interrupted("message", [] { unbounded_buffer<int> buffer; send(buffer, 1); receive(buffer); });
	task_group outer;
	const auto status = outer.run_and_wait([&] {
		parallel_for(0, 100000, [&](int each) {
			if (each == 10)
				outer.cancel();
		});
	});
	say("canceled: %d", status);
}

struct Counted {
	static std::atomic<int> alive;
	int value;
	Counted(int value = 0) : value(value) { ++alive; }
	Counted(const Counted &other) : value(other.value)
	{
		if (value == 666)
			throw std::runtime_error("copied");
		++alive;
	}
	Counted &operator=(const Counted &) = default;
	~Counted() { --alive; }
};
std::atomic<int> Counted::alive{0};

void queues()
{
	{
		concurrent_queue<Counted> queue;
		Counted item;
		say("queue: empty %d %d", queue.empty(), queue.try_pop(item));
		for (int each = 0; each < 100; ++each)
			queue.push(each);
		say("queue: size %u", static_cast<unsigned>(queue.unsafe_size()));
		int sum = 0;
		for (auto each = queue.unsafe_begin(); each != queue.unsafe_end(); ++each)
			sum += each->value;
		say("queue: sum %d", sum);
		for (int each = 0; each < 40; ++each)
			queue.try_pop(item);
		say("queue: item %d first %d alive %d", item.value, queue.unsafe_begin()->value, Counted::alive.load());
		attempt("queue: an item that cannot be copied", [&] {
			concurrent_queue<Counted> other;
			Counted bad(1);
			bad.value = 666;
			other.push(bad);
		});
		concurrent_queue<Counted> copy(queue);
		say("queue: copy %u", static_cast<unsigned>(copy.unsafe_size()));
		copy.clear();
		say("queue: cleared %u %d", static_cast<unsigned>(copy.unsafe_size()), copy.empty());
		copy.push(5);
		concurrent_queue<Counted> moved(std::move(copy));
		say("queue: moved %u", static_cast<unsigned>(moved.unsafe_size()));
	}
	say("queue: alive %d", Counted::alive.load());
	concurrent_queue<int> numbers;
	std::atomic<int> taken{0};
	std::atomic<long long> sum{0};
	parallel_invoke(
		[&] {
			parallel_for(0, 5000, [&](int each) { numbers.push(each); });
		},
		[&] {
			while (taken < 5000) {
				int number;
				if (numbers.try_pop(number)) {
					sum += number;
					++taken;
				} else {
					Context::Yield();
				}
			}
		});
	say("queue: across tasks %lld", sum.load());
	struct Large {
		char bytes[300];
	};
	concurrent_queue<Large> large;
	Large one{};
	for (int each = 0; each < 5; ++each) {
		one.bytes[299] = static_cast<char>(each);
		large.push(one);
	}
	large.try_pop(one);
	large.try_pop(one);
	say("queue: large %d", one.bytes[299]);
}

void vectors()
{
	{
		concurrent_vector<Counted> vector;
		say("vector: %u %u", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()));
		vector.push_back(1);
		say("vector: %u %u", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()));
		vector.grow_by(10);
		say("vector: %u %u", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()));
		vector.reserve(100);
		say("vector: %u %u", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()));
		vector.grow_to_at_least(40);
		say("vector: %u %d %d", static_cast<unsigned>(vector.size()), vector[0].value, vector[39].value);
		vector.resize(20);
		say("vector: %u %u alive %d", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()), Counted::alive.load());
		vector.shrink_to_fit();
		say("vector: %u %u %d alive %d", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()), vector[0].value,
			Counted::alive.load());
		attempt("vector: too far", [&] { vector.at(20); });
		attempt("vector: much too far", [&] { vector.at(2000); });
		attempt("vector: too much room", [&] { vector.reserve(vector.max_size() + 1); });
		concurrent_vector<Counted> copy(vector);
		vector.clear();
		say("vector: %u %u copy %u %u alive %d", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()),
			static_cast<unsigned>(copy.size()), static_cast<unsigned>(copy.capacity()), Counted::alive.load());
		vector.shrink_to_fit();
		say("vector: %u", static_cast<unsigned>(vector.capacity()));
		vector = copy;
		vector.swap(copy);
		say("vector: %u %u %d", static_cast<unsigned>(vector.size()), static_cast<unsigned>(vector.capacity()), vector[0].value);
		concurrent_vector<Counted> sized(33, Counted(4));
		say("vector: %u %u %d", static_cast<unsigned>(sized.size()), static_cast<unsigned>(sized.capacity()), sized[32].value);
		sized = vector;
		say("vector: %u %u %d", static_cast<unsigned>(sized.size()), static_cast<unsigned>(sized.capacity()), sized[0].value);
	}
	say("vector: alive %d", Counted::alive.load());
	concurrent_vector<int> numbers;
	parallel_for(0, 10000, [&](int each) { numbers.push_back(each); });
	parallel_for(0, 100, [&](int) { numbers.grow_by(37, 1); });
	say("vector: across tasks %u %lld", static_cast<unsigned>(numbers.size()), std::accumulate(numbers.begin(), numbers.end(), 0LL));
}

void maps()
{
	concurrent_unordered_map<int, int> map;
	parallel_for(0, 5000, [&](int each) { map.insert({each, each * 2}); });
	long long sum = 0;
	for (const auto &pair : map)
		sum += pair.second;
	say("map: %u %lld %u", static_cast<unsigned>(map.size()), sum, static_cast<unsigned>(map.unsafe_bucket_count()));
}

class Counter : public agent {
public:
	explicit Counter(ISource<int> &source) : source_(source) {}
	int sum = 0;

protected:
	void run() override
	{
		for (int number = receive(source_); number >= 0; number = receive(source_))
			sum += number;
		done();
	}

private:
	ISource<int> &source_;
};

void agents()
{
	unbounded_buffer<int> buffer;
	Counter counter(buffer);
	say("agent: %d", counter.status());
	attempt("agent: too long", [&] { agent::wait(&counter, 10); });
	say("agent: start %d", counter.start());
	say("agent: start again %d", counter.start());
	for (int number = 1; number <= 100; ++number)
		send(buffer, number);
	send(buffer, -1);
	const auto ended = agent::wait(&counter);
	say("agent: %d sum %d", ended, counter.sum);
	say("agent: %d cancel %d", counter.status(), counter.cancel());
	Counter other(buffer), third(buffer);
	say("agent: cancel %d", other.cancel());
	say("agent: %d start %d", other.status(), other.start());
	agent *both[] = {&third, &other};
	agent_status status;
	size_t index = 9;
	agent::wait_for_one(2, both, status, index);
	say("agents: one %d %u", status, static_cast<unsigned>(index));
	third.start();
	send(buffer, -1);
	agent_status statuses[2];
	agent::wait_for_all(2, both, statuses);
	say("agents: all %d %d", statuses[0], statuses[1]);

	overwrite_buffer<int> last;
	transformer<int, std::string> text([](int number) { return std::to_string(number * 2); });
	single_assignment<std::string> first;
	text.link_target(&first);
	send(text, 21);
	send(text, 22);
	say("message: %s", receive(first).c_str());
	send(last, 1);
	send(last, 2);
	say("message: %d %d", receive(last), receive(last));
	call<int> called([&](int number) { send(last, number + 100); });
	timer<int> later(20, 5, &called, false);
	later.start();
	while (receive(last) != 105)
		Context::Yield();
	say("timer: %d", receive(last));
	int number = 0;
	say("message: %d", try_receive(buffer, number));
	attempt("message: too long", [&] { receive(buffer, 10); });
	attempt("message: linked twice", [&] {
		single_assignment<int> target;
		buffer.link_target(&target);
		buffer.link_target(&target);
	});
	unbounded_buffer<int> left, right;
	auto joined = make_join(&left, &right);
	send(left, 1);
	send(right, 2);
	const auto both_values = receive(joined);
	say("joined: %d %d", std::get<0>(both_values), std::get<1>(both_values));
}

void policies()
{
	const PolicyElementKey keys[] = {SchedulerKind, MaxConcurrency, MinConcurrency, TargetOversubscriptionFactor, LocalContextCacheSize,
		ContextStackSize, ContextPriority, SchedulingProtocol, DynamicProgressFeedback, WinRTInitialization};
	SchedulerPolicy policy;
	for (const PolicyElementKey key : keys)
		say("policy %d: %x", key, policy.GetPolicyValue(key));
	attempt("policy: unknown", [&] { policy.GetPolicyValue(MaxPolicyElementKey); });
	attempt("policy: unknown", [&] { policy.SetPolicyValue(MaxPolicyElementKey, 1); });
	attempt("policy: limits alone", [&] { policy.SetPolicyValue(MinConcurrency, 1); });
	attempt("policy: limits alone", [&] { policy.SetPolicyValue(MaxConcurrency, 1); });
	const unsigned tried[] = {0, 1, 2, 3, 6, 7, 15, 16, static_cast<unsigned>(-7), static_cast<unsigned>(-8), static_cast<unsigned>(-15), 0xffff, 0x7fffffff};
	for (const PolicyElementKey key : keys)
		if (key != MinConcurrency && key != MaxConcurrency)
			for (const unsigned value : tried)
				attempt(("policy " + std::to_string(key) + " to " + std::to_string(static_cast<int>(value))).c_str(),
					[&] { say("before %x", policy.SetPolicyValue(key, value)); });
	attempt("policy: limits", [&] { policy.SetConcurrencyLimits(3, 2); });
	attempt("policy: limits", [&] { policy.SetConcurrencyLimits(0, 0); });
	attempt("policy: limits", [&] { policy.SetConcurrencyLimits(0, 2); });
	attempt("policy: limits", [&] { policy.SetConcurrencyLimits(2, 2); });
	attempt("policy: limits", [&] { policy.SetConcurrencyLimits(MaxExecutionResources, 2); });
	attempt("policy: limits", [&] { policy.SetConcurrencyLimits(MaxExecutionResources, MaxExecutionResources); });
	say("policy: %x %x", policy.GetPolicyValue(MinConcurrency), policy.GetPolicyValue(MaxConcurrency));
	attempt("policy: made wrong", [&] { SchedulerPolicy other(2, MinConcurrency, 5, MaxConcurrency, 1); });
	attempt("policy: made with an unknown key", [&] { SchedulerPolicy other(1, 77, 5); });
	SchedulerPolicy made(3, MinConcurrency, 1, MaxConcurrency, 2, ContextStackSize, 256);
	policy = made;
	say("policy: %x %x %x", policy.GetPolicyValue(MinConcurrency), policy.GetPolicyValue(MaxConcurrency), policy.GetPolicyValue(ContextStackSize));
}

void __cdecl count_one(void *data)
{
	++*static_cast<std::atomic<int> *>(data);
}

void schedulers()
{
	attempt("scheduler: a late default", [&] { Scheduler::SetDefaultSchedulerPolicy(SchedulerPolicy()); });
	attempt("scheduler: detached from the default", [&] { CurrentScheduler::Detach(); });
	const HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	std::atomic<int> count{0};
	const unsigned before = CurrentScheduler::Id();
	CurrentScheduler::Create(SchedulerPolicy(2, MinConcurrency, 1, MaxConcurrency, 1));
	say("scheduler: another %d processors %u", CurrentScheduler::Id() != before, CurrentScheduler::GetNumberOfVirtualProcessors());
	say("scheduler: policy %x", CurrentScheduler::GetPolicy().GetPolicyValue(MaxConcurrency));
	attempt("scheduler: attached twice", [&] { CurrentScheduler::Get()->Attach(); });
	attempt("scheduler: no event", [&] { CurrentScheduler::RegisterShutdownEvent(nullptr); });
	CurrentScheduler::RegisterShutdownEvent(closed);
	for (int each = 0; each < 50; ++each)
		CurrentScheduler::ScheduleTask(count_one, &count);
	ScheduleGroup *group = CurrentScheduler::CreateScheduleGroup();
	const unsigned references = group->Reference() - 1;
	group->Reference();
	say("group: %u %u", references, group->Release());
	say("group: %u", group->Release());
	group->ScheduleTask(count_one, &count);
	group->Release();
	// With one processor, the second task runs only because the first gives its place away while it waits.
	event first, second;
	task_group tasks;
	tasks.run([&] {
		first.set();
		second.wait();
	});
	first.wait();
	tasks.run([&] { second.set(); });
	tasks.wait();
	say("scheduler: closed %lu", WaitForSingleObject(closed, 0));
	CurrentScheduler::Detach();
	say("scheduler: back %d", CurrentScheduler::Id() == before);
	say("scheduler: closed %lu ran %d", WaitForSingleObject(closed, 5000), count.load());
	Scheduler *made = Scheduler::Create(SchedulerPolicy());
	say("scheduler: %u", made->Reference());
	say("scheduler: %u", made->Release());
	made->Attach();
	say("scheduler: %u", made->Release());
	CurrentScheduler::Detach();
	CloseHandle(closed);
}

void contexts()
{
	Context *self = Context::CurrentContext();
	say("context: %d group %x processor %x blocked %d", self->GetId() == Context::Id(), Context::ScheduleGroupId(), Context::VirtualProcessorId(),
		self->IsSynchronouslyBlocked());
	attempt("context: lets itself go", [&] { self->Unblock(); });
	task_group tasks;
	std::atomic<bool> let_go{false};
	tasks.run([&] {
		say("task: group %d", Context::ScheduleGroupId() != UINT_MAX);
		wait(20);
		say("task: blocked %d", self->IsSynchronouslyBlocked());
		let_go = true;
		self->Unblock();
	});
	Context::Block();
	say("context: %d", let_go.load());
	tasks.wait();
	void *memory = Alloc(100);
	memset(memory, 1, 100);
	Free(memory);
	say("processors: %d nodes %u", GetProcessorCount() == CurrentScheduler::GetNumberOfVirtualProcessors(), GetProcessorNodeCount());
	say("places: %d %d", CurrentScheduler::IsAvailableLocation(location::current()), location::from_numa_node(0) == location::from_numa_node(0));
	attempt("places: a node too many", [&] { location::from_numa_node(1000); });
	say("version: %d", GetOSVersion());
	say("spins: %u", details::_SpinCount::_Value());
}

void later_tasks()
{
	auto chain = create_task([] { return 20; }).then([](int number) { return number + 1; });
	say("task: %d", chain.get());
	auto failing = create_task([]() -> int { throw std::runtime_error("later"); });
	attempt("task: failed", [&] { failing.get(); });
	std::vector<task<int>> several;
	for (int each = 0; each < 10; ++each)
		several.push_back(create_task([each] { return each; }));
	const auto results = when_all(several.begin(), several.end()).get();
	say("tasks: %d", std::accumulate(results.begin(), results.end(), 0));
	cancellation_token_source source;
	event begun;
	const cancellation_token stop = source.get_token();
	auto stopped = create_task([&] {
		begun.set();
		while (!stop.is_canceled())
			Context::Yield();
		cancel_current_task();
	}, source.get_token());
	begun.wait();
	source.cancel();
	say("task: %d", stopped.wait());
}

}

int main(int count, char **arguments)
{
	std::set_terminate([] {
		attempt("terminate", [] { throw; });
		_exit(3);
	});
	const struct {
		const char *name;
		void (*run)();
	} parts[] = {{"schedulers", schedulers}, {"policies", policies}, {"locks", locks}, {"events", events}, {"groups", groups}, {"algorithms", algorithms}, {"queues", queues},
		{"vectors", vectors}, {"maps", maps}, {"agents", agents}, {"contexts", contexts}, {"later", later_tasks}};
	comparing = count < 2;
	say("before: scheduler %x context %x processors %x", CurrentScheduler::Id(), Context::Id(), CurrentScheduler::GetNumberOfVirtualProcessors());
	attempt("before: detach", [&] { CurrentScheduler::Detach(); });
	for (const auto &part : parts)
		if (comparing || !strcmp(arguments[1], "all") || !strcmp(arguments[1], part.name))
			part.run();
	if (comparing && lines != _countof(expected) - 1) {
		++different;
		printf("FAIL %u lines of %u\n", static_cast<unsigned>(lines), static_cast<unsigned>(_countof(expected) - 1));
	}
	if (!different)
		puts(comparing ? "concurrency: checks passed" : "concurrency: finished");
	return different != 0;
}
