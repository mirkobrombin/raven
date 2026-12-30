#include "unwind.h"
#include "x86_context.h"
#include "child_process.h"
#include "kernel_context.h"
#include "mutex.h"
#include "event.h"
#include "guest_events.h"
#include "kernel_waits.h"
#include "security_attributes.h"
#include "shared_file.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace raven {

namespace {

// The events and semaphores of a wait the scheduler looks at by itself are held back from the guest meanwhile: a set or release the
// guest made itself would not tell the scheduler to look again (guest_events.h).
class EventsHeld {
public:
	EventsHeld(NativeObjects &objects, const std::vector<uint64_t> &handles)
	{
		if (!GuestEvents::active())
			return;
		for (const uint64_t handle : handles)
			if (auto object = objects.object(handle); object && object->guest_workable()) {
				object->hold_from_guest();
				events.push_back(std::move(object));
			}
	}
	~EventsHeld()
	{
		for (const auto &event : events)
			event->give_back_to_guest();
	}
	EventsHeld(const EventsHeld &) = delete;
	EventsHeld &operator=(const EventsHeld &) = delete;

private:
	std::vector<std::shared_ptr<KernelObject>> events;
};

constexpr uint64_t current_thread_pseudo = UINT64_MAX - 1;
constexpr uint32_t wait_timeout = 0x102, wait_failed = UINT32_MAX, wait_io_completion = 0xc0, wait_abandoned = 0x80;

uint32_t thread_token_error(uint32_t status)
{
	switch (status) {
	case 0xc0000005U: return 998;
	case 0xc0000022U: return 5;
	case 0xc0000008U: case 0xc0000024U: return 6;
	case 0xc000007cU: return 1008;
	case 0xc00000a5U: return 1346;
	case 0xc00000a6U: return 1347;
	case 0xc00000a8U: return 1349;
	case 0xc00000bbU: return 50;
	default: return 87;
	}
}

uint32_t thread_access(uint32_t requested)
{
	uint32_t access = requested & 0x1fffff;
	if (requested & (0x10000000U | 0x02000000U)) access |= 0x1fffff;
	if (requested & 0x80000000U) access |= 0x20048;
	if (requested & 0x40000000U) access |= 0x20037;
	if (requested & 0x20000000U) access |= 0x120000;
	if (access & 0x40) access |= 0x800;
	if (access & 0x20) access |= 0x400;
	return access;
}

struct SemaphoreState {
	std::atomic<int32_t> count{0};
	int32_t maximum = 0;
};

// A semaphore without a name lives in the process's table (kernel_waits.h); a named one in the memory the processes share.
class SemaphoreObject : public KernelObject {
public:
	~SemaphoreObject() override
	{
		if (waits_object)
			raven_waits_close(kernel_waits(), waits_object);
	}
	std::u16string_view type_name() const override { return u"Semaphore"; }
	std::u16string_view object_name() const override { return shared ? std::u16string_view(shared->name) : std::u16string_view(); }
	bool closes_beside() const override { return true; }
	uint32_t table_semaphore() const override { return waits_object; }
	// The guest releases a semaphore of the process's table itself.
	bool guest_workable() const override { return waits_object != 0; }
	int guest_descriptor() const override { return waits_object ? raven_waits_semaphore_descriptor(kernel_waits(), waits_object) : -1; }
	int signaled(uint32_t) const override
	{
		uint32_t count = 0;
		if (waits_object)
			return raven_waits_query(kernel_waits(), waits_object, &count) == 0 && count > 0;
		return state->count.load() > 0;
	}
	bool try_consume(uint32_t thread) override
	{
		if (waits_object)
			return raven_waits_wait(kernel_waits(), thread, &waits_object, 1, 0, 0, 0) == 0;
		auto current = state->count.load();
		while (current > 0)
			if (state->count.compare_exchange_weak(current, current - 1))
				return true;
		return false;
	}
	void consume(uint32_t thread) override { try_consume(thread); }
	std::atomic<uint32_t> *wait_word() const override { return shared ? reinterpret_cast<std::atomic<uint32_t> *>(&state->count) : nullptr; }
	SemaphoreState local;
	SemaphoreState *state = &local;
	std::shared_ptr<SharedFile> shared;
	uint32_t waits_object = 0;
};

// A named event: its state is shared memory, so a program in another process of the prefix sees it set.
struct EventState {
	std::atomic<uint32_t> signaled{0};
	uint32_t manual = 0;
};

// A waitable timer: signaled from its due time on, a notification timer until it is set again, a synchronization timer until one
// wait takes it. A periodic timer moves its due time on by its period each time it fires.
class WaitableTimerObject : public KernelObject {
public:
	explicit WaitableTimerObject(bool manual) : manual(manual) {}
	std::u16string_view type_name() const override { return u"Timer"; }
	int signaled(uint32_t) const override
	{
		const auto now = std::chrono::steady_clock::now();
		if (due && now >= *due) {
			state = true;
			if (period.count() > 0) {
				while (*due <= now)
					*due += period;
			} else {
				due.reset();
			}
		}
		return state ? 1 : 0;
	}
	void consume(uint32_t) override
	{
		if (!manual)
			state = false;
	}
	std::optional<std::chrono::steady_clock::time_point> wakes_at() const override { return due; }
	void set(std::chrono::steady_clock::time_point when, std::chrono::milliseconds every)
	{
		state = false;
		due = when;
		period = every;
	}
	void cancel() { due.reset(); }

private:
	bool manual;
	mutable bool state = false;
	mutable std::optional<std::chrono::steady_clock::time_point> due;
	std::chrono::milliseconds period{0};
};

class SharedEventObject : public KernelObject {
public:
	std::u16string_view type_name() const override { return u"Event"; }
	std::u16string_view object_name() const override { return shared ? std::u16string_view(shared->name) : std::u16string_view(); }
	int signaled(uint32_t) const override { return state->signaled.load() ? 1 : 0; }
	bool try_consume(uint32_t) override { return state->manual || state->signaled.exchange(0) == 1; }
	void consume(uint32_t thread) override { try_consume(thread); }
	int set_state(bool value) override
	{
		const int previous = int(state->signaled.exchange(value ? 1 : 0));
		if (value) {
			wake_word(&state->signaled);
			announce_shared_change();
		}
		return previous;
	}
	std::atomic<uint32_t> *wait_word() const override { return &state->signaled; }
	EventState *state = nullptr;
	std::shared_ptr<SharedFile> shared;
};

// A registered wait: the callback runs on a guest thread once the object is signaled or the time runs out.
// A thread pool due time is a FILETIME: negative for an interval from now in units of 100 ns, otherwise a system time, already passed
// when zero.
std::chrono::steady_clock::time_point pool_due_time(int64_t due)
{
	using namespace std::chrono;
	auto when = steady_clock::now();
	if (due < 0)
		return when + microseconds(-due / 10);
	const auto now_1601 = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count() + 11644473600000000LL;
	if (const auto ahead = due / 10 - now_1601; ahead > 0)
		when += microseconds(ahead);
	return when;
}

// A wait registered with RegisterWaitForSingleObject, or a thread pool wait: that one has a callback instance and its own handle, and
// runs once each time it is set.
class WaitRegistration : public KernelObject {
public:
	uint64_t handle = 0, callback = 0, context = 0, instance = 0, self = 0;
	uint32_t timeout = 0, flags = 0;
	std::chrono::steady_clock::time_point deadline;
	bool active = true;
	std::shared_ptr<GuestThread> running;
};

// A timer of a timer queue: its callback runs on a guest thread when it is due, and again every period until it is deleted. A thread
// pool timer is one too; it has a callback instance, starts unset, and its callback takes the instance, the context and the timer.
class QueueTimer : public KernelObject {
public:
	uint64_t handle = 0, callback = 0, parameter = 0, instance = 0;
	uint32_t period = 0, flags = 0;
	// A multimedia timer of winmm.dll: its number, which its callback receives first; with TIME_CALLBACK_EVENT_SET or _PULSE the
	// callback is an event the timer sets or pulses.
	uint32_t multimedia = 0;
	std::chrono::steady_clock::time_point deadline;
	bool active = true, closed = false;
	std::shared_ptr<GuestThread> running;
};

class TimerQueue : public KernelObject {
public:
	std::vector<std::shared_ptr<QueueTimer>> timers;
};

class WorkObject : public KernelObject {
public:
	uint64_t callback = 0, parameter = 0;
	std::vector<std::shared_ptr<GuestThread>> running;
	// The guest RTL's thread_pool_work for this item once the pool's workers run it: callback, context, handle and the submissions not
	// yet finished.
	uint64_t block = 0;
};

// A private pool only bounds its threads; work items run on guest threads whichever pool they name.
class PoolObject : public KernelObject {
public:
	uint32_t minimum = 0, maximum = 500;
	// What its threads' stacks reserve and have from the start, once it was asked or given.
	std::optional<std::pair<uint64_t, uint64_t>> stack;
};

// The handles of the work items made with a cleanup group in their environment, closed together with it.
class CleanupGroupObject : public KernelObject {
public:
	std::vector<uint64_t> members;
};

}

bool run_user_apcs(KernelContext &context)
{
	auto &me = context.threads.current();
	bool ran = false;
	while (!me.apcs.empty()) {
		const auto apc = me.apcs.front();
		me.apcs.pop_front();
		const auto arguments = apc.arguments.empty() ? std::vector<uint64_t>{apc.parameter} : apc.arguments;
		const auto result = context.call(apc.routine, arguments);
		if (result.stop != NativeStop::returned)
			throw result;
		ran = true;
	}
	return ran;
}

namespace {

// The thread object of each guest thread that a handle names, by thread id.
class ThreadObjects {
public:
	void keep(uint32_t id, const std::shared_ptr<ThreadObject> &object)
	{
		// The ids of threads whose last handle went are dropped once they are as many as the rest.
		if (known.size() >= prune_at) {
			std::erase_if(known, [](const auto &entry) { return entry.second.expired(); });
			prune_at = std::max<size_t>(64, known.size() * 2);
		}
		known[id] = object;
	}

	std::shared_ptr<ThreadObject> object(const std::shared_ptr<GuestThread> &thread)
	{
		if (const auto found = known.find(thread->id); found != known.end())
			if (auto object = found->second.lock())
				return object;
		auto object = std::make_shared<ThreadObject>(thread);
		keep(thread->id, object);
		return object;
	}

private:
	std::map<uint32_t, std::weak_ptr<ThreadObject>> known;
	size_t prune_at = 64;
};

}

void register_thread_api(ApiRegistry &registry, KernelContext &context)
{
	auto &threads = context.threads;
	auto &objects = context.objects;
	// Thread handles are per object; one thread object per guest thread keeps handle identity stable. The handles keep it, not this:
	// an ended thread whose last handle is closed is gone, as on Windows, with the end object its waits used.
	auto handle_of = std::make_shared<ThreadObjects>();
	const auto thread_from = [&threads, &objects](uint64_t handle) -> std::shared_ptr<GuestThread> {
		if (handle == current_thread_pseudo || handle == 0xfffffffeULL)
			return threads.find(threads.current_id());
		const auto object = objects.object_as<ThreadObject>(handle);
		return object ? object->thread : nullptr;
	};

	const auto run_apcs = [&context]() { return run_user_apcs(context); };
	// The objects of the process's table the handles stand for, in their order; empty when one of them is not in the table.
	const auto table_objects = [](NativeObjects &objects, const std::vector<uint64_t> &handles) {
		std::vector<uint32_t> table;
		for (const auto handle : handles) {
			uint32_t object = 0;
			if (const auto event = objects.object_as<EventObject>(handle))
				object = event->table_object();
			else if (const auto mutex = objects.object_as<MutexObject>(handle))
				object = mutex->table_object();
			else if (const auto semaphore = objects.object_as<SemaphoreObject>(handle))
				object = semaphore->waits_object;
			else if (const auto thread = objects.object_as<ThreadObject>(handle))
				object = NativeThreads::end_object(*thread->thread);
			if (!object)
				return std::vector<uint32_t>{};
			table.push_back(object);
		}
		return table;
	};
	// Waits for any or all of the handles; returns the Windows wait code.
	const auto wait_for = [&objects, &threads, run_apcs, table_objects](ApiCall &call, const std::vector<uint64_t> &handles, bool all, uint32_t milliseconds, bool alertable) -> uint32_t {
		const uint32_t id = threads.current_id();
		const auto *me = &threads.current();
		if (handles.empty() || handles.size() > 64) {
			call.set_last_error(87);
			return wait_failed;
		}
		std::vector<uint64_t> resolved = handles;
		for (auto &handle : resolved)
			if (handle == current_thread_pseudo) {
				call.set_last_error(6);
				return wait_failed;
			}
		WaitedObjects waited(objects, resolved);
		const auto states = [&]() {
			std::vector<int> result;
			for (size_t index = 0; index < resolved.size(); ++index)
				result.push_back(waited.signaled(index, id));
			return result;
		};
		std::optional<std::chrono::steady_clock::time_point> wake;
		if (milliseconds != UINT32_MAX)
			wake = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
		const auto ready = [&] {
			const auto now = states();
			if (alertable && !me->apcs.empty())
				return true;
			return all ? std::all_of(now.begin(), now.end(), [](int state) { return state == 1; }) :
				std::any_of(now.begin(), now.end(), [](int state) { return state == 1; });
		};
		bool looked = false;
		// Objects of the process's table are taken there, all at once for a wait for all, and an abandoned mutex is reported as such.
		const auto table = table_objects(objects, resolved);
		// Objects other processes share, when the wait is for them alone, with the words they change.
		std::vector<std::shared_ptr<KernelObject>> held;
		std::vector<std::atomic<uint32_t> *> words;
		if (table.empty() && threads.waits_outside() && NativeThreads::can_wait_words())
			for (const auto handle : resolved) {
				auto object = objects.object(handle);
				auto *word = object ? object->wait_word() : nullptr;
				if (!word) {
					held.clear();
					words.clear();
					break;
				}
				held.push_back(std::move(object));
				words.push_back(word);
			}
		for (;;) {
			// Objects of the process's table are taken there, and only whether their handles may be waited for is looked at first: reading
			// each one's state cost more than the wait, a call into the kernel each where its objects are the kernel's (native/waits).
			std::vector<int> current;
			if (!table.empty()) {
				for (size_t index = 0; index < resolved.size(); ++index)
					if (const int state = waited.usable(index); state < 0) {
						call.set_last_error(state == -3 ? 5 : 6);
						return wait_failed;
					}
			} else {
				current = states();
				for (const auto state : current)
					if (state < 0) {
						call.set_last_error(state == -3 ? 5 : 6);
						return wait_failed;
					}
			}
			if (!table.empty()) {
				if (const uint32_t taken = raven_waits_wait(kernel_waits(), id, table.data(), uint32_t(table.size()), all, 0, 0); taken != wait_timeout)
					return taken;
				// A pulse granted to this thread alone (see EventPulses) is not in the table: the event shows it to its wait.
				if (!all) {
					current = states();
					for (size_t index = 0; index < current.size(); ++index)
						if (current[index] == 1 && waited.try_consume(index, id))
							return uint32_t(index);
				}
			} else if (all) {
				if (std::all_of(current.begin(), current.end(), [](int state) { return state == 1; })) {
					bool taken = true;
					for (size_t index = 0; index < resolved.size(); ++index)
						taken = waited.try_consume(index, id) && taken;
					if (taken)
						return 0;
				}
			} else {
				for (size_t index = 0; index < current.size(); ++index)
					if (current[index] == 1 && waited.try_consume(index, id))
						return uint32_t(index);
			}
			if (milliseconds == 0 || (wake && std::chrono::steady_clock::now() >= *wake)) {
				if (!(alertable && !threads.current().apcs.empty())) {
					// A wait that has run out still takes in once what the host finished meanwhile: a program that only polls with a zero
					// timeout would otherwise never see a pipe or a socket transfer complete.
					if (!looked) {
						looked = true;
						if (threads.block(ready, std::chrono::steady_clock::now()))
							continue;
					}
					return wait_timeout;
				}
			}
			// Running APCs needs the thread stopped, and so does blocking in a serial process, where the guest that spins in the stub holds
			// the only task. A parallel guest spins in its own task while this host frame blocks, so a wait the other side ends soon never
			// stops the thread.
			if (call.process.serving() && (!call.process.parallel() || (alertable && !threads.current().apcs.empty()))) {
				call.process.decline_served();
				return 0;
			}
			if (alertable && !threads.current().apcs.empty() && run_apcs())
				return wait_io_completion;
			if (milliseconds == 0 || (wake && std::chrono::steady_clock::now() >= *wake))
				return wait_timeout;
			// Where one host thread runs every guest thread, such a wait stands in the table's line instead, and the scheduler reads what
			// the table told it (see NativeThreads::wait_in_line).
			if (!threads.waits_outside() && !table.empty()) {
				raven_waits_take_apcs(kernel_waits(), id);
				if (alertable && !threads.current().apcs.empty())
					continue;
				if (const uint32_t result = threads.wait_in_line(table, all, alertable, wake); result != raven_wait_unlined) {
					if (result < 64 || (result >= wait_abandoned && result < wait_abandoned + 64) || result == wait_timeout)
						return result;
					if (result == wait_io_completion) {
						raven_waits_take_apcs(kernel_waits(), id);
						if (run_apcs())
							return wait_io_completion;
					}
					continue;
				}
			}
			// A wait on objects of the process's table alone blocks its host thread there, outside the runtime, until whoever sets what
			// it waits for wakes it with what it took (see native/waits). The others are looked at again when something may have ended them.
			if (threads.waits_outside() && !table.empty()) {
				raven_waits_take_apcs(kernel_waits(), id);
				if (alertable && !threads.current().apcs.empty())
					continue;
				// The thread that sets one of them lets this one run first (see NativeThreads::hand_over_to).
				struct Announced {
					NativeThreads &threads;
					GuestThread &self;
					Announced(NativeThreads &threads, GuestThread &self, const std::vector<uint32_t> &table) : threads(threads), self(self)
					{
						threads.announce(self, table);
					}
					~Announced()
					{
						threads.withdraw(self);
					}
				} announced(threads, threads.current(), table);
				const uint32_t result = threads.wait_outside([&](std::optional<std::chrono::steady_clock::time_point> until) {
					uint64_t timeout = raven_wait_infinite;
					if (until)
						timeout = uint64_t(std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::nanoseconds>(*until - std::chrono::steady_clock::now()).count()));
					return raven_waits_wait(kernel_waits(), id, table.data(), uint32_t(table.size()), all, alertable, timeout);
				}, wake);
				if (result < 64 || (result >= wait_abandoned && result < wait_abandoned + 64))
					return result;
				if (result == wait_io_completion) {
					raven_waits_take_apcs(kernel_waits(), id);
					if (run_apcs())
						return wait_io_completion;
				}
				if (result == wait_timeout)
					return wait_timeout;
				continue;
			}
			// A wait on shared objects alone sleeps on their words, outside the runtime as well; an APC it is called away for is looked at
			// above when it is alertable.
			if (!held.empty()) {
				auto &self = threads.current();
				const uint32_t result = threads.wait_outside([&](std::optional<std::chrono::steady_clock::time_point> until) {
					return NativeThreads::sleep_on_words(self, held, words, all, until);
				}, wake);
				if (result < 64 || result == wait_timeout)
					return result;
				continue;
			}
			// A timer among the handles turns signaled at its due time with nobody announcing it: the wait looks again then.
			auto until = wake;
			for (size_t index = 0; index < resolved.size(); ++index)
				if (const auto due = waited.wakes_at(index); due && (!until || *due < *until))
					until = due;
			const EventsHeld held(objects, resolved);
			// A thread of another process ends with no help from a thread here: for the check for a deadlock, the wait is one on the host.
			std::optional<HostWait> remote;
			if (std::any_of(resolved.begin(), resolved.end(), [&](uint64_t handle) { return objects.object_as<RemoteThreadObject>(handle) != nullptr; }))
				remote.emplace();
			threads.block(ready, until);
		}
	};
	// RAVEN_TRACE_TIMEOUTS names every wait given at least the milliseconds it holds (a second when it holds no number): what it was
	// given, how it ended and after how long, and whether it timed out before its time. A program that gives up on a wait shows what
	// the wait really did.
	const auto wait = [wait_for, &objects, &threads](ApiCall &call, const std::vector<uint64_t> &handles, bool all, uint32_t milliseconds,
				  bool alertable) -> uint32_t {
		if (!traced_waits_from() || milliseconds < *traced_waits_from())
			return wait_for(call, handles, all, milliseconds, alertable);
		const auto start = std::chrono::steady_clock::now();
		const uint32_t result = wait_for(call, handles, all, milliseconds, alertable);
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		const bool early = result == wait_timeout && milliseconds != UINT32_MAX && elapsed + 50 < int64_t(milliseconds);
		{
			std::string line;
			char text[256];
			std::snprintf(text, sizeof text, "raven: at %lld process %d thread %u wait of %u ms for %s of",
				(long long)std::chrono::duration_cast<std::chrono::milliseconds>(start.time_since_epoch()).count(), int(::getpid()), threads.current_id(), milliseconds,
				all ? "all" : "any");
			line += text;
			for (const auto handle : handles) {
				const auto object = objects.object(handle);
				std::snprintf(text, sizeof text, " %llx %s%s%s", (unsigned long long)handle,
					object ? to_utf8(std::u16string(object->type_name())).c_str() : "?", object && !object->object_name().empty() ? ":" : "",
					object ? to_utf8(std::u16string(object->object_name())).c_str() : "");
				line += text;
				if (const auto *shared = dynamic_cast<const EventObject *>(object.get()); shared && shared->shared_inode())
					line += ":inode " + std::to_string(shared->shared_inode());
			}
			std::snprintf(text, sizeof text, " ended %x after %lld ms%s error %u\n", result, (long long)elapsed, early ? " EARLY" : "", call.last_error());
			line += text;
			[[maybe_unused]] const auto written = ::write(STDERR_FILENO, line.data(), line.size());
		}
		return result;
	};
	registry.add("WaitForSingleObject", 2, [wait](ApiCall &call) { call.ret(wait(call, {call[0]}, false, call.u32(1), false)); });
	registry.add("WaitForSingleObjectEx", 3, [wait](ApiCall &call) { call.ret(wait(call, {call[0]}, false, call.u32(1), call.u32(2))); });
	// A handle array holds handles of the program's width; the 32-bit pseudo handles widen to the values the 64-bit side knows them by.
	// The array of handles a wait is given, in one read of the guest's memory: one read for each handle cost more than the wait itself.
	const auto handles_at = [](ApiCall &call, uint64_t array, uint32_t count) {
		const size_t width = call.pointer_width();
		const auto bytes = call.read(array, count * width);
		std::vector<uint64_t> handles(count);
		for (uint32_t index = 0; index < count; ++index) {
			if (width == 8) {
				std::memcpy(&handles[index], bytes.data() + index * 8, 8);
				continue;
			}
			uint32_t value = 0;
			std::memcpy(&value, bytes.data() + index * 4, 4);
			handles[index] = value >= 0xfffffffaU ? uint64_t(int64_t(int32_t(value))) : value;
		}
		return handles;
	};
	// The end of a native timeout: a LARGE_INTEGER in 100-nanosecond units, negative for a time from now and positive for a system time.
	// Without one, or with one too far away to count, there is none.
	const auto native_wake = [](ApiCall &call, uint64_t timeout) -> std::optional<std::chrono::steady_clock::time_point> {
		if (!timeout)
			return std::nullopt;
		const int64_t interval = call.load<int64_t>(timeout);
		uint64_t from_now = 0;
		if (interval < 0) {
			from_now = uint64_t(-(interval + 1)) + 1;
		} else {
			const auto since_epoch = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch());
			const uint64_t now = uint64_t(since_epoch.count() / 100) + filetime_epoch_offset;
			from_now = uint64_t(interval) > now ? uint64_t(interval) - now : 0;
		}
		// A hundred years and more is forever.
		if (from_now > 100ULL * 365 * 24 * 3600 * 10000000ULL)
			return std::nullopt;
		return std::chrono::steady_clock::now() + std::chrono::nanoseconds(from_now * 100);
	};
	const auto multiple = [wait, handles_at, &objects, &threads](ApiCall &call, bool alertable) {
		const uint32_t count = call.u32(0);
		if (count > 64 || !call[1]) {
			call.fail(87, wait_failed);
			return;
		}
		const auto handles = handles_at(call, call[1], count);
		// RAVEN_TRACE_WAITS also names what a wait for several objects is given: each handle, its type and whether it is signaled.
		static const bool traced = std::getenv("RAVEN_TRACE_WAITS") != nullptr;
		if (traced && call.u32(3)) {
			std::fprintf(stderr, "raven: thread %u waits for %s of", threads.current_id(), call.u32(2) ? "all" : "any");
			for (const auto handle : handles) {
				const auto object = objects.object(handle);
				std::fprintf(stderr, " %llx %s %d", (unsigned long long)handle, object ? to_utf8(std::u16string(object->type_name())).c_str() : "?",
					objects.signaled(handle, threads.current_id()));
			}
			std::fprintf(stderr, "\n");
		}
		call.ret(wait(call, handles, call.u32(2), call.u32(3), alertable));
	};
	registry.add("WaitForMultipleObjects", 4, [multiple](ApiCall &call) { multiple(call, false); });
	registry.add("WaitForMultipleObjectsEx", 5, [multiple](ApiCall &call) { multiple(call, call.u32(4)); });
	// The native waits wait as the Win32 ones do, for a native timeout (native_wake), and their results are the same numbers:
	// STATUS_WAIT_0 and STATUS_ABANDONED_WAIT_0 plus the index, STATUS_USER_APC and STATUS_TIMEOUT. A wait that fails answers the
	// status of its error.
	const auto native_wait = [wait, native_wake](ApiCall &call, const std::vector<uint64_t> &handles, bool all, bool alertable, uint64_t timeout) {
		uint32_t milliseconds = UINT32_MAX;
		if (const auto wake = native_wake(call, timeout)) {
			const auto left = std::chrono::ceil<std::chrono::milliseconds>(*wake - std::chrono::steady_clock::now()).count();
			milliseconds = uint32_t(std::clamp<int64_t>(left, 0, UINT32_MAX - 1));
		}
		const uint32_t before = call.last_error();
		const uint32_t result = wait(call, handles, all, milliseconds, alertable);
		const uint32_t error = call.last_error();
		call.set_last_error(before);
		call.ret(result != wait_failed ? result : error == 6 ? 0xc0000008U : error == 5 ? 0xc0000022U : 0xc000000dU);
	};
	registry.add("NtWaitForSingleObject", 3, [native_wait](ApiCall &call) { native_wait(call, {call[0]}, false, call.u32(1) & 0xff, call[2]); });
	// NtWaitForMultipleObjects: wait type 0 waits for all of the handles, 1 for any.
	registry.add("NtWaitForMultipleObjects", 5, [native_wait, handles_at](ApiCall &call) {
		const uint32_t count = call.u32(0);
		if (!count || count > 64 || !call[1] || call.u32(2) > 1) {
			call.ret(0xc000000dU);
			return;
		}
		native_wait(call, handles_at(call, call[1], count), call.u32(2) == 0, call.u32(3) & 0xff, call[4]);
	});
	// The input event follows the explicit handles, so a signaled handle wins a wait-any tie.
	const auto message_wait = [&context, &objects, &threads, handles_at, run_apcs](ApiCall &call, uint32_t count, uint64_t array,
			uint32_t milliseconds, uint32_t mask, uint32_t flags) -> uint32_t {
		// 0x2000 is the bit WPF's dispatcher asks for with the input ones; nothing here raises it.
		if (count > 63 || (count && !array) || (flags & ~7U) || (mask & ~0x3dffU)) {
			call.set_last_error(87);
			return wait_failed;
		}
		const auto handles = count ? handles_at(call, array, count) : std::vector<uint64_t>{};
		for (uint32_t index = 0; index < count; ++index) {
			if (std::find(handles.begin(), handles.begin() + index, handles[index]) != handles.begin() + index) {
				call.set_last_error(87);
				return wait_failed;
			}
		}
		const uint32_t id = threads.current_id();
		const auto me = threads.find(id);
		const bool all = flags & 1, alertable = flags & 2, available = flags & 4;
		const auto input = [&] {
			const auto status = context.queue_status ? context.queue_status(id, mask, false) : 0;
			return (available ? status >> 16 : status & 0xffffU) != 0;
		};
		std::optional<std::chrono::steady_clock::time_point> wake;
		if (milliseconds != UINT32_MAX)
			wake = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
		WaitedObjects waited(objects, handles);
		for (;;) {
			std::vector<int> states;
			for (size_t index = 0; index < handles.size(); ++index) {
				const int state = handles[index] == current_thread_pseudo ? -2 : waited.signaled(index, id);
				if (state < 0) {
					call.set_last_error(state == -3 ? 5 : 6);
					return wait_failed;
				}
				states.push_back(state);
			}
			if (all) {
				if (std::all_of(states.begin(), states.end(), [](int state) { return state == 1; }) && input()) {
					bool taken = true;
					for (size_t index = 0; index < handles.size(); ++index) taken = waited.try_consume(index, id) && taken;
					if (taken) return 0;
				}
			} else {
				// The queue is looked at even when an object ends the wait: a message another process sent meanwhile then reaches the next
				// PeekMessage (NativeWindows::queue_status).
				const bool queued = input();
				for (size_t index = 0; index < states.size(); ++index)
					if (states[index] == 1 && waited.try_consume(index, id)) return uint32_t(index);
				if (queued) return count;
			}
			if (alertable && !me->apcs.empty() && run_apcs()) return wait_io_completion;
			if (!milliseconds || (wake && std::chrono::steady_clock::now() >= *wake)) return wait_timeout;
			auto until = wake;
			for (size_t index = 0; index < handles.size(); ++index)
				if (const auto due = waited.wakes_at(index); due && (!until || *due < *until)) until = due;
			// A thread that waits here and takes no message shows frames as message retrieval does, and looks again as often.
			if (context.present_frames)
				if (const auto look = context.present_frames(); !until || look < *until) until = look;
			HostWait waiting;
			const EventsHeld held(objects, handles);
			threads.block([&] {
				if (alertable && !me->apcs.empty()) return true;
				bool any = false, every = true;
				for (size_t index = 0; index < handles.size(); ++index) {
					const int state = waited.signaled(index, id);
					if (state < 0) return true;
					any |= state == 1;
					every &= state == 1;
				}
				return all ? every && input() : any || input();
			}, until);
		}
	};
	registry.add("MsgWaitForMultipleObjects", 5, [message_wait](ApiCall &call) {
		call.ret(message_wait(call, call.u32(0), call[1], call.u32(3), call.u32(4), call.u32(2) ? 1 : 0));
	});
	registry.add("MsgWaitForMultipleObjectsEx", 5, [message_wait](ApiCall &call) {
		call.ret(message_wait(call, call.u32(0), call[1], call.u32(2), call.u32(3), call.u32(4)));
	});
	registry.add("WaitMessage", 0, [message_wait](ApiCall &call) {
		call.ret(message_wait(call, 0, 0, UINT32_MAX, 0x1cff, 0) == wait_failed ? 0 : 1);
	});
	registry.add("SignalObjectAndWait", 4, [wait, &objects, &registry, &threads](ApiCall &call) {
		const auto type = objects.type_name(call[0]);
		// The answers of the wait: -3 for a handle without SYNCHRONIZE, another negative number for one that cannot be waited for.
		const int state = objects.signaled(call[1], threads.current_id());
		if ((type != u"Event" && type != u"Semaphore" && type != u"Mutant") || (state < 0 && state != -3)) {
			call.fail(6, wait_failed);
			return;
		}
		if (state == -3 || (type == u"Semaphore" && !(objects.access_of(call[0]) & 2))) {
			call.fail(5, wait_failed);
			return;
		}
		if (type == u"Event") {
			if (const auto status = objects.set_event(call[0], true).status) {
				call.fail(status == 0xc0000022U ? 5 : 6, wait_failed);
				return;
			}
		} else {
			auto release = call.with({call[0], 1, 0});
			registry.handler(type == u"Semaphore" ? "ReleaseSemaphore" : "ReleaseMutex")(release);
			if (!release.result) {
				call.ret(wait_failed);
				return;
			}
		}
		call.ret(wait(call, {call[1]}, false, call.u32(2), call.u32(3)));
	});
	registry.add("Sleep", 1, [&threads](ApiCall &call) {
		const uint32_t milliseconds = call.u32(0);
		if (!milliseconds) {
			threads.yield();
			return;
		}
		std::optional<std::chrono::steady_clock::time_point> wake;
		if (milliseconds != UINT32_MAX)
			wake = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
		threads.block([] { return false; }, wake);
	});
	// How a sleep ended: its time came, it ran the thread's queued APCs, or (for a native wait) the thread was alerted.
	enum class Woken { time, apcs, alerted };
	// A sleep until the time given (forever without one), or a yield when that time has come; an alertable sleep ends early to run the
	// thread's queued APCs, and a native one also when NtAlertThread alerts the thread.
	const auto sleep = [&threads, run_apcs](std::optional<std::chrono::steady_clock::time_point> wake, bool alertable, bool native) {
		auto *me = &threads.current();
		const auto woken = [&] {
			if (alertable && native && std::exchange(me->alerted, false))
				return Woken::alerted;
			return alertable && run_apcs() ? Woken::apcs : Woken::time;
		};
		if (const auto early = woken(); early != Woken::time)
			return early;
		if (wake && *wake <= std::chrono::steady_clock::now()) {
			threads.yield();
			return Woken::time;
		}
		threads.block([me, alertable, native] { return alertable && (!me->apcs.empty() || (native && me->alerted)); }, wake);
		return woken();
	};
	registry.add("SleepEx", 2, [sleep](ApiCall &call) {
		const uint32_t milliseconds = call.u32(0);
		std::optional<std::chrono::steady_clock::time_point> wake;
		if (milliseconds != UINT32_MAX)
			wake = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
		if (sleep(wake, call.u32(1), false) == Woken::apcs)
			call.ret(wait_io_completion);
	});
	constexpr uint32_t status_alerted = 0x101, status_timeout = 0x102, status_user_apc = 0xc0;
	// NtDelayExecution: a sleep for a native timeout; an alertable one answers STATUS_USER_APC when APCs ran and STATUS_ALERTED when
	// the thread was alerted.
	registry.add("NtDelayExecution", 2, [sleep, native_wake](ApiCall &call) {
		const auto woken = sleep(native_wake(call, call[1]), call.u32(0) & 0xff, true);
		call.ret(woken == Woken::apcs ? status_user_apc : woken == Woken::alerted ? status_alerted : 0);
	});
	registry.add("NtAlertThread", 1, [thread_from](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.ret(0xc0000008U);
			return;
		}
		thread->alerted = true;
		call.ret(0);
	});
	// NtTestAlert runs the thread's APCs and takes an alert that waits for it.
	registry.add("NtTestAlert", 0, [&threads, run_apcs](ApiCall &call) {
		const bool alerted = std::exchange(threads.current().alerted, false);
		run_apcs();
		call.ret(alerted ? status_alerted : 0);
	});
	// The thread-id alerts that wait-on-address and parking are built on: an alert that comes first is kept for the next wait.
	registry.add("NtWaitForAlertByThreadId", 2, [&threads, native_wake](ApiCall &call) {
		auto *me = &threads.current();
		const auto wake = native_wake(call, call[1]);
		if (!me->alerted_by_id && !(wake && *wake <= std::chrono::steady_clock::now()))
			threads.block([me] { return me->alerted_by_id; }, wake);
		call.ret(std::exchange(me->alerted_by_id, false) ? status_alerted : status_timeout);
	});
	registry.add("NtAlertThreadByThreadId", 1, [&threads](ApiCall &call) {
		const auto thread = threads.find(uint32_t(call[0]));
		if (!thread) {
			call.ret(0xc000000bU);
			return;
		}
		thread->alerted_by_id = true;
		call.ret(0);
	});
	// The whole allocation, guard pages included: from DeallocationStack up to the base in the thread block.
	registry.add("GetCurrentThreadStackLimits", 2, [&threads](ApiCall &call) {
		const auto teb = threads.current().teb;
		call.write(call[0], call.read(teb + 0x1478, 8));
		call.write(call[1], call.read(teb + 0x08, 8));
		call.ret(0);
	});
	registry.add("SwitchToThread", 0, [&threads](ApiCall &call) { call.ret(threads.yield()); });
	// STATUS_NO_YIELD_PERFORMED when no other thread was ready to run.
	registry.add("NtYieldExecution", 0, [&threads](ApiCall &call) { call.ret(threads.yield() ? 0 : 0x40000024); });

	registry.add("CreateThread", 6, [&, handle_of](ApiCall &call) {
		const uint32_t flags = call.u32(4);
		if (flags & ~(0x4U | 0x10000U)) {
			call.fail(87);
			return;
		}
		const bool inherit = inheritable_handle(call, call[0]);
		std::shared_ptr<GuestThread> thread;
		try {
			// STACK_SIZE_PARAM_IS_A_RESERVATION makes the size the reservation; otherwise it is only the commit, rounded up to a megabyte,
			// inside the program's own reservation.
			const uint64_t size = flags & 0x10000U ? call[1] : std::max(threads.default_stack_reserve, (call[1] + 0xfffff) & ~uint64_t(0xfffff));
			thread = threads.create(call[2], call[3], size ? size : 1024 * 1024, flags & 4);
		} catch (const std::runtime_error &) {
			call.fail(8);
			return;
		}
		auto object = std::make_shared<ThreadObject>(thread);
		const auto made = objects.add_object(object);
		if (made.status) {
			threads.terminate(thread, 0);
			call.fail(8);
			return;
		}
		handle_of->keep(thread->id, object);
		objects.set_inherit(made.value, inherit);
		if (call[5]) call.store<uint32_t>(call[5], thread->id);
		call.ret(made.value);
	});
	registry.add("ExitThread", 1, [&threads](ApiCall &call) { threads.exit_current(call.u32(0)); });
	registry.add("FreeLibraryAndExitThread", 2, [&threads](ApiCall &call) { threads.exit_current(call.u32(1)); });
	// A work item runs on a thread of its own, whose handle nobody keeps.
	registry.add("QueueUserWorkItem", 3, [&registry, &objects](ApiCall &call) {
		const auto create = registry.find("CreateThread");
		ApiCall inner(call.process, call.environment, {0, 0, call[0], call[1], 0, 0});
		create->second(inner);
		if (!inner.result) {
			call.ret(0);
			return;
		}
		objects.close(inner.result);
		call.ret(1);
	});
	// BindIoCompletionCallback: every bound file posts to one completion port of the process, with its callback as the key, and the guest
	// RTL's worker threads hand each finished operation to its callback. The threads start with the first binding.
	// The guest's threads take turns on one thread here, so the first binding is guarded by a flag they wait on in turn: a mutex of the
	// host would stop them all when a thread is switched out while it makes the port and another comes to bind.
	struct IoBinding {
		uint64_t port = 0;
		bool busy = false;
	};
	const auto hold = [&threads](const std::shared_ptr<IoBinding> &binding) {
		threads.block([binding] { return !binding->busy; }, std::nullopt);
		binding->busy = true;
		return std::shared_ptr<void>(nullptr, [binding](void *) { binding->busy = false; });
	};
	auto io_binding = std::make_shared<IoBinding>();
	registry.add("BindIoCompletionCallback", 3, [&registry, &context, io_binding, hold](ApiCall &call) {
		const auto associate = registry.find("CreateIoCompletionPort");
		const auto create = registry.find("CreateThread");
		if (!call[1] || !associate || !create) {
			call.fail(87);
			return;
		}
		const auto held = hold(io_binding);
		if (!io_binding->port) {
			uint64_t worker, dequeue;
			try {
				worker = context.modules.resolve({"raven-rtl.dll", "RavenIoCompletionWorker", 0, false, 0});
				dequeue = context.modules.resolve({"kernel32.dll", "GetQueuedCompletionStatus", 0, false, 0});
			} catch (const std::exception &) {
				call.fail(50);
				return;
			}
			ApiCall made(call.process, call.environment, {UINT64_MAX, 0, 0, 0});
			associate->second(made);
			if (!made.result) {
				call.ret(0);
				return;
			}
			const auto binding = context.allocator.allocate(16);
			call.store_pointer(binding, dequeue);
			call.store_pointer(binding + 8, made.result);
			for (int index = 0; index < 2; ++index) {
				ApiCall thread(call.process, call.environment, {0, 0, worker, binding, 0, 0});
				create->second(thread);
				if (thread.result)
					context.objects.close(thread.result);
			}
			io_binding->port = made.result;
		}
		ApiCall bound(call.process, call.environment, {call[0], io_binding->port, call[1], 0});
		associate->second(bound);
		call.ret(bound.result ? 1 : 0);
	});
	// CreateThreadpoolIo binds a file to the pool in the same way, to a completion port of its own whose key is the I/O object: the callback,
	// its context and the count of its callbacks running, which the guest RTL's threads keep.
	auto pool_binding = std::make_shared<IoBinding>();
	registry.add("CreateThreadpoolIo", 4, [&registry, &context, pool_binding, hold](ApiCall &call) {
		const auto associate = registry.find("CreateIoCompletionPort");
		const auto create = registry.find("CreateThread");
		if (!call[1] || !associate || !create) {
			call.fail(87, 0);
			return;
		}
		const auto held = hold(pool_binding);
		if (!pool_binding->port) {
			uint64_t worker, dequeue;
			try {
				worker = context.modules.resolve({"raven-rtl.dll", "RavenThreadpoolIoWorker", 0, false, 0});
				dequeue = context.modules.resolve({"kernel32.dll", "GetQueuedCompletionStatus", 0, false, 0});
			} catch (const std::exception &) {
				call.fail(50, 0);
				return;
			}
			ApiCall made(call.process, call.environment, {UINT64_MAX, 0, 0, 0});
			associate->second(made);
			if (!made.result) {
				call.ret(0);
				return;
			}
			const auto binding = context.allocator.allocate(16);
			call.store_pointer(binding, dequeue);
			call.store_pointer(binding + 8, made.result);
			for (int index = 0; index < 2; ++index) {
				ApiCall thread(call.process, call.environment, {0, 0, worker, binding, 0, 0});
				create->second(thread);
				if (thread.result)
					context.objects.close(thread.result);
			}
			pool_binding->port = made.result;
		}
		const auto io = context.allocator.allocate(24);
		call.store_pointer(io, call[1]);
		call.store_pointer(io + 8, call[2]);
		call.store<uint32_t>(io + 16, 0);
		ApiCall bound(call.process, call.environment, {call[0], pool_binding->port, io, 0});
		associate->second(bound);
		if (!bound.result) {
			call.ret(0);
			return;
		}
		call.ret(io);
	});
	// Every finished operation is handed to the callback, so there is nothing to note before one starts or after one fails at once.
	registry.add("StartThreadpoolIo", 1, [](ApiCall &) {});
	registry.add("CancelThreadpoolIo", 1, [](ApiCall &) {});
	// The callbacks already running finish; the object stays where it is, as a packet still queued for it may yet be handed out.
	registry.add("WaitForThreadpoolIoCallbacks", 2, [&threads](ApiCall &call) {
		if (!call[0])
			return;
		auto &process = call.process;
		const uint64_t running = call[0] + 16;
		threads.block([&process, running] {
			uint32_t count = 0;
			const auto bytes = process.read_memory(running, 4);
			std::memcpy(&count, bytes.data(), 4);
			return count == 0;
		}, std::nullopt);
	});
	registry.add("CloseThreadpoolIo", 1, [](ApiCall &) {});
	registry.add("GetExitCodeThread", 2, [thread_from, &objects](ApiCall &call) {
		if (const auto remote = objects.object_as<RemoteThreadObject>(call[0])) {
			call.store<uint32_t>(call[1], remote->code().value_or(259));
			call.ret(1);
			return;
		}
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		call.store<uint32_t>(call[1], thread->state == GuestThread::State::done ? thread->exit_code : 259);
		call.ret(1);
	});
	registry.add("TerminateThread", 2, [thread_from, &threads](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		threads.terminate(thread, call.u32(1));
		call.ret(1);
	});
	registry.add("SuspendThread", 1, [thread_from, &threads](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6, UINT32_MAX);
			return;
		}
		const auto previous = threads.suspend(*thread);
		if (previous == UINT32_MAX)
			call.fail(5, UINT32_MAX);
		else
			call.ret(previous);
	});
	registry.add("ResumeThread", 1, [thread_from, &objects, &threads](ApiCall &call) {
		// The main thread of a child that was started suspended runs when this opens its gate.
		if (const auto child = objects.object_as<ChildThreadObject>(call[0])) {
			call.ret(child->resume());
			return;
		}
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6, UINT32_MAX);
			return;
		}
		const auto previous = thread->suspend_count;
		threads.resume(*thread);
		call.ret(uint32_t(previous));
	});
	// The registers of a thread as a CONTEXT, from where the thread stopped: the control and integer groups, the floating-point
	// state, and the upper halves of the YMM registers when the context has an extended area whose mask asks for them. The .NET runtime
	// takes all of it from a thread it interrupts for a collection, and puts it back when the thread goes on.
	registry.add("GetThreadContext", 2, [thread_from, &threads](ApiCall &call) {
		if (!call[1]) {
			call.fail(87);
			return;
		}
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		const auto &state = thread->id == threads.current_id() ? call.process.context() : thread->snapshot.context;
		const bool wide = call.pointer_width() == 8;
		const auto put_extended = [&] {
			const uint64_t area = context_extended_area(call.process, call[1], wide);
			if (!area)
				return;
			const uint64_t asked = call.load<uint64_t>(area) & x64_context::avx_mask;
			call.store<uint64_t>(area, asked);
			if (asked)
				call.write(area + x64_context::extended_header, native_avx(state));
		};
		if (!wide) {
			auto context = call.read(call[1], x86_context::size);
			read_x86_context(state, context);
			call.write(call[1], context);
			put_extended();
			call.ret(1);
			return;
		}
		const auto &registers = state.registers;
		// Parts that this processor's contexts don't have are taken out of the flags.
		const uint32_t flags = call.load<uint32_t>(call[1] + 0x30) & ~0x20U;
		call.store<uint32_t>(call[1] + 0x30, flags);
		const auto put = [&](size_t at, uint64_t value) { call.store<uint64_t>(call[1] + at, value); };
		if (flags & 0x1) {
			call.store<uint16_t>(call[1] + 0x38, uint16_t(registers.cs));
			call.store<uint16_t>(call[1] + 0x42, uint16_t(registers.ss));
			call.store<uint32_t>(call[1] + 0x44, uint32_t(registers.eflags));
			put(0x98, registers.rsp);
			put(0xf8, registers.rip);
		}
		if (flags & 0x2) {
			put(0x78, registers.rax); put(0x80, registers.rcx); put(0x88, registers.rdx); put(0x90, registers.rbx);
			put(0xa0, registers.rbp); put(0xa8, registers.rsi); put(0xb0, registers.rdi);
			put(0xb8, registers.r8); put(0xc0, registers.r9); put(0xc8, registers.r10); put(0xd0, registers.r11);
			put(0xd8, registers.r12); put(0xe0, registers.r13); put(0xe8, registers.r14); put(0xf0, registers.r15);
		}
		// The segments of data, and that of the thread's block in 32-bit code, are the same for every program; no debug register is ever set.
		if (flags & 0x4)
			for (const auto &[at, segment] : {std::pair<size_t, uint16_t>{0x3a, 0x2b}, {0x3c, 0x2b}, {0x3e, 0x53}, {0x40, 0x2b}})
				call.store<uint16_t>(call[1] + at, segment);
		if (flags & 0x10)
			for (size_t at = 0x48; at < 0x78; at += 8)
				put(at, 0);
		if ((flags & 0x8) && state.xstate.size() >= 512) {
			call.write(call[1] + x64_context::float_area, std::span<const uint8_t>(state.xstate.data(), 512));
			call.write(call[1] + x64_context::mxcsr, std::span<const uint8_t>(state.xstate.data() + 24, 4));
		}
		put_extended();
		call.ret(1);
	});
	// The registers of a suspended thread from a CONTEXT, which it continues with when resumed: the control and integer groups,
	// the floating-point state, and the upper halves of the YMM registers from an extended area, which are cleared when its mask leaves
	// them out. A thread that is not suspended, the caller among them, keeps its registers: Windows leaves the outcome of that undefined.
	registry.add("SetThreadContext", 2, [thread_from, &threads, &context](ApiCall &call) {
		if (!call[1]) {
			call.fail(87);
			return;
		}
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		if (thread->id == threads.current_id() || !thread->suspend_count) {
			call.fail(5);
			return;
		}
		const bool wide = call.pointer_width() == 8;
		NativeContext asked;
		if (!wide) {
			asked = thread->snapshot.context;
			apply_x86_context(asked, call.read(call[1], x86_context::size));
		}
		auto registers = wide ? thread->snapshot.context.registers : asked.registers;
		const uint32_t flags = wide ? call.load<uint32_t>(call[1] + 0x30) : 0;
		const auto get = [&](size_t at) { return call.load<uint64_t>(call[1] + at); };
		if (flags & 0x1) {
			// The flags a program may change: the status flags, direction and trap; the rest stay as the processor needs them.
			registers.eflags = (registers.eflags & ~uint64_t(0xdd5)) | (call.load<uint32_t>(call[1] + 0x44) & 0xdd5);
			registers.rsp = get(0x98);
			registers.rip = get(0xf8);
		}
		if (flags & 0x2) {
			registers.rax = get(0x78); registers.rcx = get(0x80); registers.rdx = get(0x88); registers.rbx = get(0x90);
			registers.rbp = get(0xa0); registers.rsi = get(0xa8); registers.rdi = get(0xb0);
			registers.r8 = get(0xb8); registers.r9 = get(0xc0); registers.r10 = get(0xc8); registers.r11 = get(0xd0);
			registers.r12 = get(0xd8); registers.r13 = get(0xe0); registers.r14 = get(0xe8); registers.r15 = get(0xf0);
		}
		context.threads.set_registers(*thread, registers);
		// The floating-point and extended state wait in the thread's saved state for its next turn; a thread that runs on a task of its
		// own has them written into its task, which holds them while the thread is paused.
		auto &state = thread->snapshot.context;
		if (!context.process.parallel() || thread->paused) {
			if (!wide)
				state.xstate = std::move(asked.xstate);
			if ((flags & 0x8) && state.xstate.size() >= 512) {
				const auto area = call.read(call[1] + x64_context::float_area, 512);
				std::memcpy(state.xstate.data(), area.data(), 512);
			}
			if (const uint64_t area = context_extended_area(call.process, call[1], wide)) {
				if (call.load<uint64_t>(area) & x64_context::avx_mask)
					set_native_avx(state, call.read(area + x64_context::extended_header, x64_context::avx_size).data());
				else
					set_native_avx(state, nullptr);
			}
			if (context.process.parallel())
				context.threads.set_xstate(*thread);
		}
		call.ret(1);
	});
	// A thread's description is a name the program gives it; it is kept per thread and handed back in memory the program frees with LocalFree.
	auto descriptions = std::make_shared<std::map<uint32_t, std::u16string>>();
	registry.add("SetThreadDescription", 2, [thread_from, descriptions](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread || !call[1]) {
			call.ret(thread ? 0x80070057U : 0x80070006U);
			return;
		}
		(*descriptions)[thread->id] = call.wide(call[1], 4096);
		call.ret(0);
	});
	registry.add("GetThreadDescription", 2, [thread_from, descriptions, &context](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread || !call[1]) {
			call.ret(thread ? 0x80070057U : 0x80070006U);
			return;
		}
		const auto found = descriptions->find(thread->id);
		const std::u16string text = found == descriptions->end() ? std::u16string() : found->second;
		const auto memory = context.allocator.allocate((text.size() + 1) * 2, true);
		if (!memory) {
			call.ret(0x8007000eU);
			return;
		}
		call.write(memory, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(text.data()), text.size() * 2));
		call.store_pointer(call[1], memory);
		call.ret(0);
	});
	registry.add("GetThreadPriorityBoost", 2, [](ApiCall &call) {
		if (call[1])
			call.store<uint32_t>(call[1], 0);
		call.ret(1);
	});
	registry.add("SetThreadPriorityBoost", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("SetThreadInformation", 4, [](ApiCall &call) { call.ret(1); });
	const auto set_thread_token = [thread_from, &objects, &threads](uint64_t handle, uint64_t token_handle) -> uint32_t {
		const auto thread = thread_from(handle);
		const auto child = objects.object_as<ChildThreadObject>(handle);
		if (!thread && !child)
			return 0xc0000008U;
		if (handle != current_thread_pseudo && handle != 0xfffffffeULL && !(objects.access_of(handle) & 0x80))
			return 0xc0000022U;
		const auto token = token_handle ? objects.object_as<AccessToken>(token_handle) : nullptr;
		if (token_handle && !token)
			return 0xc0000008U;
		if (token && !(objects.access_of(token_handle) & 4))
			return 0xc0000022U;
		if (token && token->data().type != 2)
			return 0xc00000a8U;
		if (thread) {
			if (thread->state == GuestThread::State::done)
				return 0xc000004bU;
			thread->impersonation = token;
			return 0;
		}
		const auto owner = child->owner();
		if (owner->exited())
			return 0xc000004bU;
		if (!owner->channel)
			return 0xc00000bbU;
		InheritedHandle request;
		request.kind = "process:thread-token-set";
		request.flags = 1;
		if (token) {
			InheritedHandle record;
			token->describe(record);
			record.handle_access = objects.access_of(token_handle);
			const auto made = owner->channel->send(objects, threads, std::move(record), 0);
			if (made.status) return made.status;
			request.handle = made.value;
		}
		const auto answer = owner->channel->request_process(objects, threads, std::move(request));
		return answer ? answer->access : 0xc0000001U;
	};
	registry.add("NtSetInformationThread", 4, [set_thread_token](ApiCall &call) {
		if (call.u32(1) != 5) { call.ret(0xc0000003U); return; }
		if (call.u32(3) != call.pointer_width()) { call.ret(0xc0000004U); return; }
		try {
			call.ret(set_thread_token(call[0], call.load_pointer(call[2])));
		} catch (const ApiFault &) { call.ret(0xc0000005U); }
	});
	registry.add("SetThreadToken", 2, [set_thread_token](ApiCall &call) {
		try {
			const auto status = set_thread_token(call[0] ? call.load_pointer(call[0]) : current_thread_pseudo, call[1]);
			if (status) call.fail(thread_token_error(status));
			else call.ret(1);
		} catch (const ApiFault &) { call.fail(998); }
	});
	registry.add("RevertToSelf", 0, [&threads](ApiCall &call) {
		threads.current().impersonation.reset();
		call.ret(1);
	});
	registry.add("ImpersonateSelf", 1, [&context, &threads](ApiCall &call) {
		if (call.u32(0) > 3) { call.fail(87); return; }
		auto token = std::make_shared<AccessToken>(*context.process_token);
		token->set_type(2);
		token->set_impersonation_level(call.u32(0));
		threads.current().impersonation = std::move(token);
		call.ret(1);
	});
	// The anonymous logon has no identity of its own here: tokens carry the one user of the prefix, so the thread impersonates a copy of
	// the process token at the impersonation level, which RevertToSelf drops again.
	registry.add("ImpersonateAnonymousToken", 1, [&context, thread_from](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) { call.fail(6); return; }
		auto token = std::make_shared<AccessToken>(*context.process_token);
		token->set_type(2);
		token->set_impersonation_level(2);
		thread->impersonation = std::move(token);
		call.ret(1);
	});
	registry.add("ImpersonateLoggedOnUser", 1, [&objects, &threads](ApiCall &call) {
		auto token = objects.object_as<AccessToken>(call[0]);
		if (!token) { call.fail(6); return; }
		const auto data = token->data();
		const uint32_t needed = data.type == 1 ? 0xa : 0xc;
		if ((objects.access_of(call[0]) & needed) != needed) { call.fail(5); return; }
		if (data.type == 2 && data.impersonation_level < 2) { call.fail(1346); return; }
		if (data.type == 1) {
			token = std::make_shared<AccessToken>(*token);
			token->set_type(2);
			token->set_impersonation_level(2);
		}
		threads.current().impersonation = std::move(token);
		call.ret(1);
	});
	const auto open_thread_token = [thread_from, &objects, &threads](ApiCall &call, bool native, uint32_t attributes, size_t output) {
		const auto fail = [&](uint32_t status) {
			if (native) call.ret(status);
			else call.fail(thread_token_error(status));
		};
		try {
			call.process.validate_write_memory(call[output], call.pointer_width());
			const auto thread = thread_from(call[0]);
			const auto child = objects.object_as<ChildThreadObject>(call[0]);
			if (!thread && !child) { fail(0xc0000008U); return; }
			if (call[0] != current_thread_pseudo && call[0] != 0xfffffffeULL && !(objects.access_of(call[0]) & 0x840)) {
				fail(0xc0000022U);
				return;
			}
			const auto access = token_access(call.u32(1));
			if (!access || (attributes & ~2U)) { fail(0xc000000dU); return; }
			std::shared_ptr<AccessToken> token;
			if (thread) {
				token = thread->impersonation;
			} else {
				const auto owner = child->owner();
				if (owner->exited() || !owner->channel) { fail(0xc0000008U); return; }
				InheritedHandle request;
				request.kind = "process:thread-token-open";
				request.flags = 1;
				const auto answer = owner->channel->request_process(objects, threads, std::move(request));
				if (!answer || answer->access || answer->descriptor < 0) {
					if (answer && answer->descriptor >= 0) ::close(answer->descriptor);
					fail(answer && answer->access ? answer->access : 0xc0000001U);
					return;
				}
				token = std::make_shared<AccessToken>(answer->descriptor);
			}
			if (!token) { fail(0xc000007cU); return; }
			if (!token->data().impersonation_level) { fail(0xc00000a6U); return; }
			const auto caller = threads.current().impersonation;
			if (!call.u32(2) && caller && caller->data().impersonation_level < 2) { fail(0xc00000a5U); return; }
			const auto made = objects.add_object(token);
			if (made.status) { fail(made.status); return; }
			objects.set_access(made.value, *access);
			objects.set_inherit(made.value, (attributes & 2) != 0);
			call.store_pointer(call[output], made.value);
			call.ret(native ? 0 : 1);
		} catch (const ApiFault &) { fail(0xc0000005U); }
		catch (const std::runtime_error &) { fail(0xc0000005U); }
	};
	registry.add("OpenThreadToken", 4, [open_thread_token](ApiCall &call) { open_thread_token(call, false, 0, 3); });
	registry.add("NtOpenThreadToken", 4, [open_thread_token](ApiCall &call) { open_thread_token(call, true, 0, 3); });
	registry.add("NtOpenThreadTokenEx", 5, [open_thread_token](ApiCall &call) { open_thread_token(call, true, call.u32(3), 4); });
	// NtQueryInformationThread(thread, class, buffer, length, written): THREAD_BASIC_INFORMATION (class 0) with the thread's TEB and
	// client id, and whether I/O is pending for it (ThreadIsIoPending, 16), which it never is when asked.
	registry.add("NtQueryInformationThread", 5, [thread_from, &objects](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.ret(0xc0000008U);
			return;
		}
		if (call[0] != current_thread_pseudo && call[0] != 0xfffffffeULL && !(objects.access_of(call[0]) & 0x840)) {
			call.ret(0xc0000022U);
			return;
		}
		const uint32_t type = call.u32(1);
		const size_t width = call.pointer_width();
		std::vector<uint8_t> value;
		if (type == 0) {
			value.assign(width == 8 ? 48 : 28, 0);
			const auto put = [&](size_t at, uint64_t word, size_t size) { std::memcpy(value.data() + at, &word, size); };
			put(0, thread->state == GuestThread::State::done ? 0 : 0x103, 4);
			put(width == 8 ? 8 : 4, thread->teb, width);
			put(width == 8 ? 16 : 8, ::getpid(), width);
			put(width == 8 ? 24 : 12, thread->id, width);
			put(width == 8 ? 32 : 16, 1, width);
			put(width == 8 ? 40 : 20, 8, 4);
			put(width == 8 ? 44 : 24, 8, 4);
		} else if (type == 16) {
			value.assign(4, 0);
		} else {
			call.ret(0xc0000003U);
			return;
		}
		if (call.u32(3) != value.size()) {
			call.ret(0xc0000004U);
			return;
		}
		try {
			call.process.validate_write_memory(call[2], value.size());
			if (call[4])
				call.process.validate_write_memory(call[4], 4);
			call.write(call[2], value);
			if (call[4])
				call.store<uint32_t>(call[4], uint32_t(value.size()));
			call.ret(0);
		} catch (const std::runtime_error &) {
			call.ret(0xc0000005U);
		}
	});
	registry.add("GetThreadId", 1, [&objects, thread_from](ApiCall &call) {
		if (objects.object_as<ChildThreadObject>(call[0])) {
			call.ret(1);
			return;
		}
		if (const auto remote = objects.object_as<RemoteThreadObject>(call[0])) {
			call.ret(remote->id);
			return;
		}
		const auto thread = thread_from(call[0]);
		call.ret(thread ? thread->id : 0);
		if (!thread) call.set_last_error(6);
	});
	// No thread here has I/O requests outstanding in the kernel's sense: overlapped operations complete on their own.
	registry.add("GetThreadIOPendingFlag", 2, [thread_from](ApiCall &call) {
		if (!thread_from(call[0])) {
			call.fail(6, 0);
			return;
		}
		call.store<uint32_t>(call[1], 0);
		call.ret(1);
	});
	registry.add("GetThreadPriority", 1, [thread_from](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6, 0x7fffffff);
			return;
		}
		// A thread in background processing mode runs at idle priority; its own priority returns when it leaves the mode.
		call.ret(uint32_t(thread->background ? -15 : thread->priority));
	});
	registry.add("SetThreadPriority", 2, [&threads, thread_from](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		const int32_t priority = call.i32(1);
		// Entering and leaving background processing mode are not priorities: only the thread itself may do either, entering twice or
		// leaving a mode it is not in fails, and the priority it had stays for when it leaves.
		if (priority == 0x10000 || priority == 0x20000) {
			const bool begin = priority == 0x10000;
			if (thread->id != threads.current_id()) {
				call.fail(87);
				return;
			}
			if (thread->background == begin) {
				call.fail(begin ? 400 : 401);
				return;
			}
			thread->background = begin;
			call.ret(1);
			return;
		}
		thread->priority = priority;
		call.ret(1);
	});
	registry.add("SetThreadAffinityMask", 2, [](ApiCall &call) { call.ret(1); });
	// The ideal processor of a thread: any processor of group 0 may be named, and each change returns the one before it.
	const auto processors = [] { return uint32_t(std::clamp<long>(::sysconf(_SC_NPROCESSORS_ONLN), 1, 64)); };
	// MAXIMUM_PROCESSORS (64, or 32 for a 32-bit program) only asks; a processor past the last fails with (DWORD)-1.
	registry.add("SetThreadIdealProcessor", 2, [thread_from, processors](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6, 0xffffffff);
			return;
		}
		const uint32_t ideal = call.u32(1), previous = thread->ideal_processor;
		if (ideal == (call.pointer_width() == 8 ? 64u : 32u)) {
			call.ret(previous);
			return;
		}
		if (ideal >= processors()) {
			call.fail(87, 0xffffffff);
			return;
		}
		thread->ideal_processor = uint8_t(ideal);
		call.ret(previous);
	});
	// PROCESSOR_NUMBER: the group as a word, the number and a reserved byte.
	registry.add("SetThreadIdealProcessorEx", 3, [thread_from, processors](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		if (!call[1] || call.load<uint16_t>(call[1]) != 0 || call.load<uint8_t>(call[1] + 2) >= processors()) {
			call.fail(87);
			return;
		}
		if (call[2])
			call.store<uint32_t>(call[2], uint32_t(thread->ideal_processor) << 16);
		thread->ideal_processor = call.load<uint8_t>(call[1] + 2);
		call.ret(1);
	});
	registry.add("GetThreadIdealProcessorEx", 2, [thread_from](ApiCall &call) {
		const auto thread = thread_from(call[0]);
		if (!thread) {
			call.fail(6);
			return;
		}
		if (!call[1]) {
			call.fail(87);
			return;
		}
		call.store<uint32_t>(call[1], uint32_t(thread->ideal_processor) << 16);
		call.ret(1);
	});
	registry.add("SetThreadStackGuarantee", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("OpenThread", 3, [&threads, &objects, handle_of](ApiCall &call) {
		const auto thread = threads.find(call.u32(2));
		if (!thread) {
			call.fail(87);
			return;
		}
		const auto object = handle_of->object(thread);
		const auto made = objects.add_object(object);
		if (!made.status) {
			objects.set_access(made.value, thread_access(call.u32(0)));
			objects.set_inherit(made.value, call.u32(1) != 0);
		}
		call.ret(made.status ? 0 : made.value);
	});
	registry.add("NtOpenThread", 4, [&threads, &objects, handle_of](ApiCall &call) {
		try {
			call.process.validate_write_memory(call[0], call.pointer_width());
			if (!call[3]) {
				call.ret(0xc000000dU);
				return;
			}
			uint32_t attributes = 0;
			if (call[2]) {
				const size_t width = call.pointer_width(), root_at = width == 8 ? 8 : 4;
				if (call.load<uint32_t>(call[2]) != (width == 8 ? 48 : 24) ||
					call.load_pointer(call[2] + root_at) || call.load_pointer(call[2] + root_at + width)) {
					call.ret(0xc000000dU);
					return;
				}
				attributes = call.load<uint32_t>(call[2] + root_at + 2 * width);
				if (attributes & ~0x42U) {
					call.ret(0xc00000bbU);
					return;
				}
			}
			const auto process = call.load_pointer(call[3]), id = call.load_pointer(call[3] + call.pointer_width());
			const auto thread = id <= UINT32_MAX ? threads.find(uint32_t(id)) : nullptr;
			if ((process && process != uint32_t(::getpid())) || !thread) {
				call.ret(0xc000000bU);
				return;
			}
			if (call.u32(1) & ~0xf21fffffU) {
				call.ret(0xc0000022U);
				return;
			}
			const auto object = handle_of->object(thread);
			const auto made = objects.add_object(object);
			if (!made.status) {
				objects.set_access(made.value, thread_access(call.u32(1)));
				objects.set_inherit(made.value, (attributes & 2) != 0);
				call.store_pointer(call[0], made.value);
			}
			call.ret(made.status);
		} catch (const ApiFault &) {
			call.ret(0xc0000005U);
		} catch (const std::runtime_error &) {
			call.ret(0xc0000005U);
		}
	});
	registry.add("QueueUserAPC", 3, [thread_from, &threads](ApiCall &call) {
		const auto thread = thread_from(call[1]);
		if (!thread) {
			call.fail(6);
			return;
		}
		// A thread that has ended runs no more APCs. QueueUserAPC's documentation: "When the thread is in the process of being terminated,
		// calling QueueUserAPC to add to the thread's APC queue will fail with (31) ERROR_GEN_FAILURE."
		if (thread->state == GuestThread::State::done) {
			call.fail(31);
			return;
		}
		threads.queue_apc(*thread, {call[0], call[2]});
		call.ret(1);
	});
	// QueueUserAPC2 with no flags queues the APC QueueUserAPC queues. Special user-mode APCs, which interrupt a thread that is not in
	// an alertable wait (QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC, with or without the interrupted context), are not delivered here, so
	// those flags are refused, as callers that test for them expect from a system without them.
	registry.add("QueueUserAPC2", 4, [thread_from, &threads](ApiCall &call) {
		if (call.u32(3)) {
			call.fail(87);
			return;
		}
		const auto thread = thread_from(call[1]);
		if (!thread) {
			call.fail(6);
			return;
		}
		// As in QueueUserAPC.
		if (thread->state == GuestThread::State::done) {
			call.fail(31);
			return;
		}
		threads.queue_apc(*thread, {call[0], call[2]});
		call.ret(1);
	});

	// Waitable timers live in the process; a named one is found again by its name while a handle to it is open. A completion routine
	// is accepted and not run: the timer still signals its waiters.
	auto named_timers = std::make_shared<std::map<std::u16string, std::weak_ptr<WaitableTimerObject>>>();
	const auto create_timer = [&objects, named_timers](ApiCall &call, std::u16string name, bool manual, uint32_t access) {
		if (!name.empty())
			if (const auto found = named_timers->find(name); found != named_timers->end())
				if (const auto timer = found->second.lock()) {
					const auto made = objects.add_object(timer);
					if (made.status) {
						call.fail(8, 0);
						return;
					}
					call.set_last_error(183);
					call.ret(made.value);
					return;
				}
		auto timer = std::make_shared<WaitableTimerObject>(manual);
		const auto made = objects.add_object(timer);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		if (access)
			objects.set_access(made.value, access);
		if (!name.empty())
			(*named_timers)[name] = timer;
		call.set_last_error(0);
		call.ret(made.value);
	};
	const auto text = [](ApiCall &call, uint64_t address, bool wide) {
		return !address ? std::u16string() : wide ? call.wide(address, 259) : from_utf8(call.narrow(address, 259));
	};
	registry.add("CreateWaitableTimerW", 3, [create_timer, text](ApiCall &call) { create_timer(call, text(call, call[2], true), call.u32(1) != 0, 0); });
	registry.add("CreateWaitableTimerA", 3, [create_timer, text](ApiCall &call) { create_timer(call, text(call, call[2], false), call.u32(1) != 0, 0); });
	// CreateWaitableTimerEx(attributes, name, flags, access): CREATE_WAITABLE_TIMER_MANUAL_RESET is 1; the high resolution flag needs
	// nothing more here.
	registry.add("CreateWaitableTimerExW", 4, [create_timer, text](ApiCall &call) {
		create_timer(call, text(call, call[1], true), call.u32(2) & 1, call.u32(3));
	});
	registry.add("CreateWaitableTimerExA", 4, [create_timer, text](ApiCall &call) {
		create_timer(call, text(call, call[1], false), call.u32(2) & 1, call.u32(3));
	});
	const auto open_timer = [&objects, named_timers](ApiCall &call, std::u16string name) {
		const auto found = named_timers->find(name);
		const auto timer = found == named_timers->end() ? nullptr : found->second.lock();
		if (!timer) {
			call.fail(2, 0);
			return;
		}
		const auto made = objects.add_object(timer);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	};
	registry.add("OpenWaitableTimerW", 3, [open_timer, text](ApiCall &call) { open_timer(call, text(call, call[2], true)); });
	registry.add("OpenWaitableTimerA", 3, [open_timer, text](ApiCall &call) { open_timer(call, text(call, call[2], false)); });
	// SetWaitableTimer(timer, due, period, routine, argument, resume): a negative due time is relative, in units of 100 ns; a positive one
	// is an absolute FILETIME in UTC.
	const auto set_timer = [&objects](ApiCall &call) {
		const auto timer = objects.object_as<WaitableTimerObject>(call[0]);
		if (!timer || !call[1]) {
			call.fail(timer ? 87 : 6);
			return;
		}
		const auto due = call.load<int64_t>(call[1]);
		auto when = std::chrono::steady_clock::now();
		if (due < 0) {
			when += std::chrono::microseconds(-due / 10);
		} else {
			using namespace std::chrono;
			const auto now_1601 = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count() + 11644473600000000LL;
			const auto ahead = due / 10 - now_1601;
			if (ahead > 0)
				when += microseconds(ahead);
		}
		const auto period = call.i32(2);
		timer->set(when, std::chrono::milliseconds(period > 0 ? period : 0));
		call.set_last_error(0);
		call.ret(1);
	};
	registry.add("SetWaitableTimer", 6, set_timer);
	registry.add("SetWaitableTimerEx", 7, set_timer);
	registry.add("CancelWaitableTimer", 1, [&objects](ApiCall &call) {
		const auto timer = objects.object_as<WaitableTimerObject>(call[0]);
		if (!timer) {
			call.fail(6);
			return;
		}
		timer->cancel();
		call.ret(1);
	});

	// Named kernel objects are shared with every process of the prefix, through a block of shared memory; unnamed ones stay in the process.
	const auto fail_shared = [](ApiCall &call, uint32_t error) { call.fail(error == 8 ? 8 : error, 0); };
	// A handle made with SECURITY_ATTRIBUTES whose bInheritHandle is set goes to the children created with handle inheritance.
	const auto inheriting = [&objects](auto create) {
		return [&objects, create](ApiCall &call) {
			create(call);
			if (call.result && call.result != UINT64_MAX && inheritable_handle(call, call[0]))
				objects.set_inherit(call.result, true);
		};
	};
	registry.add("CreateEventW", 4, inheriting([&objects, fail_shared](ApiCall &call) {
		if (!call[3]) {
			const auto made = objects.create_event(0x1f0003, call.u32(1) ? 0 : 1, call.u32(2) != 0);
			if (made.status) {
				call.fail(made.status == 0xc000009aU ? 4 : 87, 0);
				return;
			}
			call.set_last_error(0);
			call.ret(made.value);
			return;
		}
		const bool manual = call.u32(1) != 0, initial = call.u32(2) != 0;
		bool existed = false;
		uint32_t error = 0;
		const auto shared = SharedFile::open("event", call.wide(call[3], 259), sizeof(EventState), true, existed, error, [&](void *memory) {
			auto *state = new (memory) EventState();
			state->manual = manual;
			state->signaled = initial ? 1 : 0;
		});
		if (!shared) {
			fail_shared(call, error);
			return;
		}
		auto event = std::make_shared<SharedEventObject>();
		event->shared = shared;
		event->state = static_cast<EventState *>(shared->data);
		const auto made = objects.add_object(event);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.set_last_error(existed ? 183 : 0);
		call.ret(made.value);
	}));
	registry.add("CreateEventExW", 4, [&objects, create = registry.handler("CreateEventW")](ApiCall &call) {
		const auto access = event_access(call.u32(3));
		if (!access || (call.u32(2) & ~3U)) {
			call.fail(87);
			return;
		}
		const bool inherit = inheritable_handle(call, call[0]);
		ApiCall inner(call.process, call.environment, {call[0], call.u32(2) & 1U, call.u32(2) & 2U, call[1]});
		create(inner);
		if (inner.result) {
			objects.set_access(inner.result, *access);
			objects.set_inherit(inner.result, inherit);
		}
		call.ret(inner.result);
	});
	// Memory resource notifications are manual-reset events that the system sets while memory is low or high. Memory here is never short,
	// so the high-memory one is set and the low-memory one never is.
	registry.add("CreateMemoryResourceNotification", 1, [&objects](ApiCall &call) {
		if (call.u32(0) > 1) {
			call.fail(87, 0);
			return;
		}
		const auto made = objects.create_event(0x100001, 0, call.u32(0) == 1);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("QueryMemoryResourceNotification", 2, [&objects](ApiCall &call) {
		const int state = objects.signaled(call[0], 0);
		if (state < 0 || !call[1]) {
			call.fail(state == -2 ? 6 : 87);
			return;
		}
		call.store<uint32_t>(call[1], state ? 1 : 0);
		call.ret(1);
	});
	registry.add("OpenEventW", 3, [&objects, fail_shared](ApiCall &call) {
		if (!call[2]) {
			call.fail(87, 0);
			return;
		}
		bool existed = false;
		uint32_t error = 0;
		const auto shared = SharedFile::open("event", call.wide(call[2], 259), sizeof(EventState), false, existed, error);
		if (!shared) {
			fail_shared(call, error);
			return;
		}
		auto event = std::make_shared<SharedEventObject>();
		event->shared = shared;
		event->state = static_cast<EventState *>(shared->data);
		const auto made = objects.add_object(event);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	// The interlocked operations act on one 32-bit word of the guest. Guest threads take turns, so the host needs no atomics of its own.
	registry.add("InterlockedIncrement", 1, [](ApiCall &call) {
		const auto value = call.load<int32_t>(call[0]) + 1;
		call.store<int32_t>(call[0], value);
		call.ret(uint32_t(value));
	});
	registry.add("InterlockedDecrement", 1, [](ApiCall &call) {
		const auto value = call.load<int32_t>(call[0]) - 1;
		call.store<int32_t>(call[0], value);
		call.ret(uint32_t(value));
	});
	registry.add("InterlockedExchange", 2, [](ApiCall &call) {
		const auto old = call.load<uint32_t>(call[0]);
		call.store<uint32_t>(call[0], call.u32(1));
		call.ret(old);
	});
	registry.add("InterlockedExchangeAdd", 2, [](ApiCall &call) {
		const auto old = call.load<uint32_t>(call[0]);
		call.store<uint32_t>(call[0], old + call.u32(1));
		call.ret(old);
	});
	registry.add("InterlockedCompareExchange", 3, [](ApiCall &call) {
		const auto old = call.load<uint32_t>(call[0]);
		if (old == call.u32(2))
			call.store<uint32_t>(call[0], call.u32(1));
		call.ret(old);
	});
	// A 64-bit operand is two words on the stack of a 32-bit program, so the value is put together from them.
	registry.add("InterlockedCompareExchange64", 5, [](ApiCall &call) {
		const bool narrow = call.pointer_width() == 4;
		const uint64_t exchange = narrow ? (call[1] & 0xffffffffULL) | call[2] << 32 : call[1];
		const uint64_t comparand = narrow ? (call[3] & 0xffffffffULL) | call[4] << 32 : call[2];
		const auto old = call.load<uint64_t>(call[0]);
		if (old == comparand)
			call.store<uint64_t>(call[0], exchange);
		call.ret(old);
	});
	// Mutexes and semaphores: with a name they are shared memory the processes of the prefix all map.
	const auto make_mutex = [&objects, &threads](ApiCall &call, uint64_t name_address, bool owned) {
		auto mutex = std::make_shared<MutexObject>();
		bool existed = false;
		if (name_address) {
			mutex->leave_table();
			uint32_t error = 0;
			mutex->shared = SharedFile::open("mutex", call.wide(name_address, 259), sizeof(MutexState), true, existed, error, [](void *memory) { new (memory) MutexState(); });
			if (!mutex->shared) {
				call.fail(error, 0);
				return;
			}
			mutex->state = static_cast<MutexState *>(mutex->shared->data);
		}
		if (owned && !existed)
			mutex->try_consume(threads.current_id());
		const auto made = objects.add_object(mutex);
		if (made.status) {
			call.fail(8);
			return;
		}
		call.set_last_error(existed ? 183 : 0);
		call.ret(made.value);
	};
	registry.add("CreateMutexW", 3, inheriting([make_mutex](ApiCall &call) { make_mutex(call, call[2], call.u32(1) != 0); }));
	registry.add("CreateMutexExW", 4, inheriting([make_mutex](ApiCall &call) { make_mutex(call, call[1], (call.u32(2) & 1) != 0); }));
	registry.add("OpenMutexW", 3, [&objects](ApiCall &call) {
		if (!call[2]) {
			call.fail(87);
			return;
		}
		auto mutex = std::make_shared<MutexObject>();
		mutex->leave_table();
		bool existed = false;
		uint32_t error = 0;
		mutex->shared = SharedFile::open("mutex", call.wide(call[2], 259), sizeof(MutexState), false, existed, error);
		if (!mutex->shared) {
			call.fail(error);
			return;
		}
		mutex->state = static_cast<MutexState *>(mutex->shared->data);
		call.ret(objects.add_object(mutex).value);
	});
	registry.add("ReleaseMutex", 1, [&objects, &threads](ApiCall &call) {
		const auto mutex = objects.object_as<MutexObject>(call[0]);
		if (!mutex) {
			call.fail(6);
			return;
		}
		if (!mutex->release(threads.current_id())) {
			call.fail(288);
			return;
		}
		call.ret(1);
	});
	const auto make_semaphore = [&objects](ApiCall &call, int64_t initial, int64_t maximum, uint64_t name) {
		if (maximum <= 0 || initial < 0 || initial > maximum) {
			call.fail(87);
			return;
		}
		auto semaphore = std::make_shared<SemaphoreObject>();
		bool existed = false;
		if (name) {
			uint32_t error = 0;
			semaphore->shared = SharedFile::open("semaphore", call.wide(name, 259), sizeof(SemaphoreState), true, existed, error, [&](void *memory) {
				auto *state = new (memory) SemaphoreState();
				state->count = int32_t(initial);
				state->maximum = int32_t(maximum);
			});
			if (!semaphore->shared) {
				call.fail(error);
				return;
			}
			semaphore->state = static_cast<SemaphoreState *>(semaphore->shared->data);
		} else {
			semaphore->state->count = int32_t(initial);
			semaphore->state->maximum = int32_t(maximum);
			semaphore->waits_object = raven_waits_create(kernel_waits(), raven_semaphore, uint32_t(initial), uint32_t(maximum));
		}
		const auto made = objects.add_object(semaphore);
		if (made.status) {
			call.fail(8);
			return;
		}
		call.set_last_error(existed ? 183 : 0);
		call.ret(made.value);
	};
	registry.add("CreateSemaphoreW", 4, inheriting([make_semaphore](ApiCall &call) { make_semaphore(call, call.i32(1), call.i32(2), call[3]); }));
	registry.add("CreateSemaphoreExW", 6, inheriting([make_semaphore](ApiCall &call) { make_semaphore(call, call.i32(1), call.i32(2), call[3]); }));
	registry.add("OpenSemaphoreW", 3, [&objects](ApiCall &call) {
		if (!call[2]) {
			call.fail(87);
			return;
		}
		auto semaphore = std::make_shared<SemaphoreObject>();
		bool existed = false;
		uint32_t error = 0;
		semaphore->shared = SharedFile::open("semaphore", call.wide(call[2], 259), sizeof(SemaphoreState), false, existed, error);
		if (!semaphore->shared) {
			call.fail(error);
			return;
		}
		semaphore->state = static_cast<SemaphoreState *>(semaphore->shared->data);
		call.ret(objects.add_object(semaphore).value);
	});
	// The basic information of native objects, their only class: what a query answers goes to a buffer of exactly its size.
	const auto answer_native = [](ApiCall &call, std::initializer_list<uint32_t> words) {
		constexpr uint32_t status_invalid_info_class = 0xc0000003U, status_info_length_mismatch = 0xc0000004U, status_access_violation = 0xc0000005U;
		const uint32_t size = uint32_t(words.size() * 4);
		if (call.u32(1)) {
			call.ret(status_invalid_info_class);
			return;
		}
		if (call.u32(3) != size) {
			call.ret(status_info_length_mismatch);
			return;
		}
		if (!call[2]) {
			call.ret(status_access_violation);
			return;
		}
		uint64_t at = call[2];
		for (const auto word : words) {
			call.store<uint32_t>(at, word);
			at += 4;
		}
		if (call[4])
			call.store<uint32_t>(call[4], size);
		call.ret(0);
	};
	// MUTANT_BASIC_INFORMATION: one less the times it is held, whether by the calling thread, and whether its owner ended
	// holding it.
	registry.add("NtQueryMutant", 5, [&context, &objects, answer_native](ApiCall &call) {
		const auto mutex = objects.object_as<MutexObject>(call[0]);
		if (!mutex) {
			call.ret(objects.object(call[0]) ? 0xc0000024U : 0xc0000008U);
			return;
		}
		const auto holding = mutex->holding(context.threads.current().id);
		answer_native(call, {uint32_t(1 - int32_t(holding.depth)), (holding.mine ? 1U : 0U) | (holding.abandoned ? 0x100U : 0U)});
	});
	// IO_COMPLETION_BASIC_INFORMATION: how many packets wait.
	registry.add("NtQueryIoCompletion", 5, [&objects, answer_native](ApiCall &call) {
		const auto port = objects.object_as<CompletionPort>(call[0]);
		if (port)
			answer_native(call, {port->waiting()});
		else
			call.ret(objects.object(call[0]) ? 0xc0000024U : 0xc0000008U);
	});
	// SEMAPHORE_BASIC_INFORMATION: the count now and the highest one.
	registry.add("NtQuerySemaphore", 5, [&objects, answer_native](ApiCall &call) {
		const auto semaphore = objects.object_as<SemaphoreObject>(call[0]);
		if (!semaphore) {
			call.ret(objects.object(call[0]) ? 0xc0000024U : 0xc0000008U);
			return;
		}
		uint32_t count = 0;
		if (semaphore->waits_object)
			raven_waits_query(kernel_waits(), semaphore->waits_object, &count);
		else
			count = uint32_t(semaphore->state->count.load());
		answer_native(call, {count, uint32_t(semaphore->state->maximum)});
	});
	// TIMER_BASIC_INFORMATION: the time left, in 100 ns units, and whether the timer is signaled.
	registry.add("NtQueryTimer", 5, [&objects, answer_native](ApiCall &call) {
		const auto timer = objects.object_as<WaitableTimerObject>(call[0]);
		if (!timer) {
			call.ret(objects.object(call[0]) ? 0xc0000024U : 0xc0000008U);
			return;
		}
		const uint32_t signaled = timer->signaled(0) ? 1 : 0;
		int64_t left = 0;
		if (const auto due = timer->wakes_at())
			left = std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::nanoseconds>(*due - std::chrono::steady_clock::now()).count() / 100);
		answer_native(call, {uint32_t(left), uint32_t(uint64_t(left) >> 32), signaled, 0});
	});
	registry.add("ReleaseSemaphore", 3, [&objects](ApiCall &call) {
		const auto semaphore = objects.object_as<SemaphoreObject>(call[0]);
		const int32_t amount = call.i32(1);
		if (!semaphore) {
			call.fail(6);
			return;
		}
		if (call[2]) {
			try {
				call.process.validate_write_memory(call[2], sizeof(int32_t));
			} catch (const std::runtime_error &) {
				call.fail(998);
				return;
			}
		}
		if (semaphore->waits_object) {
			uint32_t previous = 0;
			if (amount <= 0 || raven_waits_release_semaphore(kernel_waits(), semaphore->waits_object, uint32_t(amount), &previous)) {
				call.fail(298);
				return;
			}
			if (call[2]) call.store<int32_t>(call[2], int32_t(previous));
			call.ret(1);
			// The next release of this handle the guest may make itself.
			objects.offer_to_guest(call[0]);
			return;
		}
		auto current = semaphore->state->count.load();
		for (;;) {
			if (amount <= 0 || int64_t(current) + amount > semaphore->state->maximum) {
				call.fail(298);
				return;
			}
			if (semaphore->state->count.compare_exchange_weak(current, current + amount))
				break;
		}
		if (semaphore->shared) {
			wake_word(semaphore->wait_word());
			announce_shared_change();
		}
		if (call[2]) call.store<int32_t>(call[2], current);
		call.ret(1);
	});


	// Submitted work is queued for the pool's worker threads, which the guest RTL runs: each takes one item after another from the pool's
	// completion port. Windows keeps as many workers running as there are processors and adds one when every running worker waits, or
	// when the queue has not moved for a while; a program that submits a request for a thread every time it takes an item, as .NET's
	// dispatcher does, would otherwise start a thread for each of them, all contending for the same work. Without the guest RTL (a 32-bit
	// process) every submission runs on a thread of its own.
	struct WorkPool {
		uint64_t queue = 0, worker = 0;
		bool unavailable = false;
		std::vector<std::shared_ptr<GuestThread>> workers;
		int32_t taken = 0;
		std::chrono::steady_clock::time_point progress{};
	};
	auto pool = std::make_shared<WorkPool>();
	const auto load32 = [&context](uint64_t address) {
		int32_t value = 0;
		const auto bytes = context.process.read_memory(address, 4);
		std::memcpy(&value, bytes.data(), 4);
		return value;
	};
	const auto add32 = [&context](uint64_t address, int32_t delta) {
		for (;;) {
			int32_t value = 0;
			const auto bytes = context.process.read_memory(address, 4);
			std::memcpy(&value, bytes.data(), 4);
			if (context.process.compare_exchange(address, uint32_t(value), uint32_t(value + delta), 4) == uint32_t(value))
				return;
		}
	};
	const auto work_finished = [load32](const std::shared_ptr<WorkObject> &work) {
		return std::all_of(work->running.begin(), work->running.end(), [](const auto &thread) { return thread->state == GuestThread::State::done; }) &&
			(!work->block || load32(work->block + 24) <= 0);
	};
	const auto grow = [pool, load32, &context, &threads] {
		if (!pool->queue)
			return;
		const int32_t free = load32(pool->queue + 16), queued = load32(pool->queue + 20), taken = load32(pool->queue + 24);
		const auto now = std::chrono::steady_clock::now();
		if (taken != pool->taken || queued <= 0) {
			pool->taken = taken;
			pool->progress = now;
		}
		if (queued <= free)
			return;
		std::erase_if(pool->workers, [](const auto &thread) { return thread->state == GuestThread::State::done; });
		static const size_t processors = std::max(1U, std::min(64U, std::thread::hardware_concurrency()));
		const auto running = size_t(std::count_if(pool->workers.begin(), pool->workers.end(), [](const auto &thread) {
			return thread->state == GuestThread::State::ready || thread->state == GuestThread::State::running;
		}));
		// The limit leaves room for the program's own threads under the runtime's limit on guest threads.
		const bool stalled = now - pool->progress >= std::chrono::milliseconds(500);
		if ((running >= processors && !stalled) || pool->workers.size() >= 192)
			return;
		// A new thread maps its stack, which a serial guest answered without stopping cannot have done: the next decision adds it.
		if (context.process.serving() && !context.process.parallel())
			return;
		try {
			pool->workers.push_back(threads.create(pool->worker, pool->queue, 1024 * 1024, false));
		} catch (const std::runtime_error &) {
			return;
		}
		pool->progress = now;
	};
	threads.add_service(grow);
	threads.add_pump(grow);
	threads.add_external([pool, load32] { return pool->queue && load32(pool->queue + 20) > 0; });
	registry.add("CreateThreadpoolWork", 3, [&objects](ApiCall &call) {
		auto work = std::make_shared<WorkObject>();
		work->callback = call[0];
		work->parameter = call[1];
		const auto made = objects.add_object(work);
		call.ret(made.status ? 0 : made.value);
		// TP_CALLBACK_ENVIRON: the version, then the pool and the cleanup group as pointers.
		if (!made.status && call[2])
			if (const auto group = objects.object_as<CleanupGroupObject>(call.load_pointer(call[2] + 2 * call.pointer_width())))
				group->members.push_back(made.value);
	});
	registry.add("SubmitThreadpoolWork", 1, [&registry, &objects, &threads, &context, pool, add32, grow](ApiCall &call) {
		// A submission wakes a worker and may start one, which needs the thread stopped: answered without stopping, a call that gave up
		// half way would run again and queue its work twice.
		if (call.process.serving()) {
			call.process.decline_served();
			return;
		}
		const auto work = objects.object_as<WorkObject>(call[0]);
		if (!work)
			return;
		const auto associate = registry.find("CreateIoCompletionPort");
		const auto post = registry.find("PostQueuedCompletionStatus");
		if (!pool->queue && !pool->unavailable) {
			pool->unavailable = true;
			uint64_t dequeue = 0;
			try {
				if (call.pointer_width() == 8 && associate && post) {
					pool->worker = context.modules.resolve({"raven-rtl.dll", "RavenThreadpoolWorker", 0, false, 0});
					dequeue = context.modules.resolve({"kernel32.dll", "GetQueuedCompletionStatus", 0, false, 0});
				}
			} catch (const std::exception &) {
				dequeue = 0;
			}
			if (dequeue) {
				ApiCall made(call.process, call.environment, {UINT64_MAX, 0, 0, 0});
				associate->second(made);
				if (made.result) {
					const auto queue = context.allocator.allocate(32);
					call.store_pointer(queue, dequeue);
					call.store_pointer(queue + 8, made.result);
					call.store<uint32_t>(queue + 16, 0);
					call.store<uint32_t>(queue + 20, 0);
					call.store<uint32_t>(queue + 24, 0);
					pool->queue = queue;
					pool->unavailable = false;
				}
			}
		}
		if (!pool->queue) {
			// TP_CALLBACK_INSTANCE is opaque to callbacks; the work handle itself stands in for it.
			const auto instance = context.allocator.allocate(64);
			const auto thread = threads.create(work->callback, work->parameter, 1024 * 1024, false);
			thread->arguments = {instance, work->parameter, call[0]};
			work->running.push_back(thread);
			return;
		}
		if (!work->block) {
			work->block = context.allocator.allocate(32);
			call.store_pointer(work->block, work->callback);
			call.store_pointer(work->block + 8, work->parameter);
			call.store_pointer(work->block + 16, call[0]);
			call.store<uint32_t>(work->block + 24, 0);
		}
		add32(work->block + 24, 1);
		add32(pool->queue + 20, 1);
		ApiCall posted(call.process, call.environment, {call.load_pointer(pool->queue + 8), 0, work->block, 0});
		post->second(posted);
		grow();
	});
	// Callbacks still queued run too: the completion port they wait in keeps them, so only waiting for every submission is exact here.
	registry.add("WaitForThreadpoolWorkCallbacks", 2, [&objects, &threads, work_finished](ApiCall &call) {
		const auto work = objects.object_as<WorkObject>(call[0]);
		if (!work)
			return;
		threads.block([work, work_finished] { return work_finished(work); }, std::nullopt);
	});
	registry.add("CloseThreadpoolWork", 1, [&objects](ApiCall &call) { objects.close(call[0]); });
	registry.add("CreateThreadpool", 1, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<PoolObject>());
		if (made.status)
			call.fail(8, 0);
		else
			call.ret(made.value);
	});
	// TP_POOL_STACK_INFORMATION: what is reserved and what is there from the start. The sizes the program's file names hold until a pool is
	// given others, which it only keeps: its threads are the runtime's own.
	registry.add("QueryThreadpoolStackInformation", 2, [&objects, &context](ApiCall &call) {
		const auto pool = objects.object_as<PoolObject>(call[0]);
		if (!pool || !call[1]) {
			call.fail(87);
			return;
		}
		const uint64_t width = call.pointer_width();
		if (!pool->stack) {
			constexpr uint64_t headers_at = 0x3c, stack_sizes_at = 24 + 72;
			const uint64_t image = call.load_pointer(context.environment.peb() + 2 * width);
			const uint64_t at = image + call.load<uint32_t>(image + headers_at) + stack_sizes_at;
			pool->stack = {call.load_pointer(at), call.load_pointer(at + width)};
		}
		call.store_pointer(call[1], pool->stack->first);
		call.store_pointer(call[1] + width, pool->stack->second);
		call.ret(1);
	});
	registry.add("SetThreadpoolStackInformation", 2, [&objects](ApiCall &call) {
		const auto pool = objects.object_as<PoolObject>(call[0]);
		if (!pool || !call[1]) {
			call.fail(87);
			return;
		}
		pool->stack = {call.load_pointer(call[1]), call.load_pointer(call[1] + call.pointer_width())};
		call.ret(1);
	});
	registry.add("CloseThreadpool", 1, [&objects](ApiCall &call) { objects.close(call[0]); });
	registry.add("SetThreadpoolThreadMaximum", 2, [&objects](ApiCall &call) {
		if (const auto pool = objects.object_as<PoolObject>(call[0]))
			pool->maximum = call.u32(1);
	});
	registry.add("SetThreadpoolThreadMinimum", 2, [&objects](ApiCall &call) {
		const auto pool = objects.object_as<PoolObject>(call[0]);
		if (!pool) {
			call.fail(87);
			return;
		}
		pool->minimum = call.u32(1);
		call.ret(1);
	});
	registry.add("CreateThreadpoolCleanupGroup", 0, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<CleanupGroupObject>());
		if (made.status)
			call.fail(8, 0);
		else
			call.ret(made.value);
	});
	// The members' timers stop and their callbacks finish (queued ones run too: the pool's completion port keeps them), then their handles close.
	registry.add("CloseThreadpoolCleanupGroupMembers", 3, [&objects, &threads, work_finished](ApiCall &call) {
		const auto group = objects.object_as<CleanupGroupObject>(call[0]);
		if (!group)
			return;
		std::vector<std::shared_ptr<WorkObject>> works;
		std::vector<std::shared_ptr<QueueTimer>> timers;
		for (const auto member : group->members) {
			if (const auto work = objects.object_as<WorkObject>(member))
				works.push_back(work);
			if (const auto timer = objects.object_as<QueueTimer>(member)) {
				timer->active = false;
				timer->closed = true;
				timers.push_back(timer);
			}
		}
		threads.block([works, timers, work_finished] {
			const auto done = [](const auto &thread) { return !thread || thread->state == GuestThread::State::done; };
			return std::all_of(works.begin(), works.end(), work_finished) &&
				std::all_of(timers.begin(), timers.end(), [done](const auto &timer) { return done(timer->running); });
		}, std::nullopt);
		for (const auto member : group->members)
			objects.close(member);
		group->members.clear();
	});
	registry.add("CloseThreadpoolCleanupGroup", 1, [&objects](ApiCall &call) { objects.close(call[0]); });
	// The pool adds a thread when its queue stops moving, so a long callback needs no notice.
	registry.add("CallbackMayRunLong", 1, [](ApiCall &call) { call.ret(1); });

	// Registered waits are checked whenever every thread waits; a satisfied one starts its callback on a new guest thread.
	auto registrations = std::make_shared<std::vector<std::shared_ptr<WaitRegistration>>>();
	threads.add_pump([registrations, &objects, &threads] {
		const auto now = std::chrono::steady_clock::now();
		for (const auto &wait : *registrations) {
			if (!wait->active || (wait->running && wait->running->state != GuestThread::State::done))
				continue;
			const bool signaled = objects.signaled(wait->handle, 0) == 1;
			const bool expired = wait->timeout != UINT32_MAX && now >= wait->deadline;
			if (!signaled && !expired)
				continue;
			if (signaled && !objects.try_consume(wait->handle, 0))
				continue;
			const auto thread = threads.create(wait->callback, wait->context, 1024 * 1024, false);
			// A thread pool wait's callback takes WAIT_OBJECT_0 or WAIT_TIMEOUT; a registered wait's, whether its time ran out.
			if (wait->instance)
				thread->arguments = {wait->instance, wait->context, wait->self, signaled ? 0u : 0x102u};
			else
				thread->arguments = {wait->context, signaled ? 0u : 1u};
			wait->running = thread;
			if (wait->instance || (wait->flags & 0x8))
				wait->active = false;
			else
				wait->deadline = now + std::chrono::milliseconds(wait->timeout);
		}
	});
	threads.add_external([registrations] {
		return std::any_of(registrations->begin(), registrations->end(), [](const auto &wait) { return wait->active; });
	});
	const auto register_wait = [&objects, registrations](ApiCall &call) {
		if (!call[0] || !call[2]) {
			call.fail(87, 0);
			return;
		}
		const auto copy = objects.duplicate(call[1]);
		if (copy.status) {
			call.fail(6, 0);
			return;
		}
		auto wait = std::make_shared<WaitRegistration>();
		wait->handle = copy.value;
		wait->callback = call[2];
		wait->context = call[3];
		wait->timeout = call.u32(4);
		wait->flags = call.u32(5);
		wait->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait->timeout);
		const auto made = objects.add_object(wait);
		if (made.status) {
			objects.close(copy.value);
			call.fail(8, 0);
			return;
		}
		registrations->push_back(wait);
		call.store_pointer(call[0], made.value);
		call.ret(1);
	};
	registry.add("RegisterWaitForSingleObject", 6, register_wait);
	const auto unregister_wait = [&objects, &threads, registrations](ApiCall &call, bool drain) {
		const auto wait = objects.object_as<WaitRegistration>(call[0]);
		if (!wait) {
			call.fail(6);
			return;
		}
		wait->active = false;
		// A caller that passes INVALID_HANDLE_VALUE waits for a callback that is still running.
		if (drain && call[1] == UINT64_MAX && wait->running)
			threads.block([wait] { return wait->running->state == GuestThread::State::done; }, std::nullopt);
		registrations->erase(std::remove(registrations->begin(), registrations->end(), wait), registrations->end());
		objects.close(wait->handle);
		objects.close(call[0]);
		if (drain && call[1] && call[1] != UINT64_MAX)
			objects.set_event(call[1], true);
		call.ret(1);
	};
	registry.add("UnregisterWait", 1, [unregister_wait](ApiCall &call) { unregister_wait(call, false); });
	registry.add("UnregisterWaitEx", 2, [unregister_wait](ApiCall &call) { unregister_wait(call, true); });

	// Thread pool waits share the pump of the registered waits. One starts unset; setting it names the object and the timeout, a null
	// object unsets it, and it runs its callback once (see the pump). The object is kept by a handle of the wait's own until it is unset.
	registry.add("CreateThreadpoolWait", 3, [&objects, &context, registrations](ApiCall &call) {
		if (!call[0]) {
			call.fail(87, 0);
			return;
		}
		auto wait = std::make_shared<WaitRegistration>();
		wait->callback = call[0];
		wait->context = call[1];
		wait->active = false;
		// TP_CALLBACK_INSTANCE is opaque to callbacks, so a block of the process stands in for it.
		wait->instance = context.allocator.allocate(64);
		const auto made = objects.add_object(wait);
		if (made.status || !wait->instance) {
			call.fail(8, 0);
			return;
		}
		wait->self = made.value;
		registrations->push_back(wait);
		// TP_CALLBACK_ENVIRON: the version, then the pool and the cleanup group as pointers.
		if (call[2])
			if (const auto group = objects.object_as<CleanupGroupObject>(call.load_pointer(call[2] + 2 * call.pointer_width())))
				group->members.push_back(made.value);
		call.ret(made.value);
	});
	// Says whether the wait was set and had not run yet, as SetThreadpoolWaitEx does.
	const auto set_pool_wait = [&objects](ApiCall &call) {
		const auto wait = objects.object_as<WaitRegistration>(call[0]);
		if (!wait || !wait->instance)
			return false;
		const bool was_set = std::exchange(wait->active, false);
		if (wait->handle)
			objects.close(std::exchange(wait->handle, 0));
		if (!call[1])
			return was_set;
		const auto copy = objects.duplicate(call[1]);
		if (copy.status)
			return was_set;
		wait->handle = copy.value;
		// No timeout is an endless wait; otherwise the timeout is a FILETIME, as a thread pool timer's due time.
		wait->timeout = call[2] ? 0 : UINT32_MAX;
		if (call[2])
			wait->deadline = pool_due_time(call.load<int64_t>(call[2]));
		wait->active = true;
		return was_set;
	};
	registry.add("SetThreadpoolWait", 3, [set_pool_wait](ApiCall &call) { set_pool_wait(call); });
	registry.add("SetThreadpoolWaitEx", 4, [set_pool_wait](ApiCall &call) { call.ret(set_pool_wait(call) ? 1 : 0); });
	// A callback starts as soon as its wait is satisfied, so none is ever queued: cancelling unsets the wait, and the call waits for the
	// callback that runs.
	registry.add("WaitForThreadpoolWaitCallbacks", 2, [&objects, &threads](ApiCall &call) {
		const auto wait = objects.object_as<WaitRegistration>(call[0]);
		if (!wait || !wait->instance)
			return;
		if (call.u32(1))
			wait->active = false;
		if (wait->running && wait->running->state != GuestThread::State::done)
			threads.block([wait] { return wait->running->state == GuestThread::State::done; }, std::nullopt);
	});
	registry.add("CloseThreadpoolWait", 1, [&objects, registrations](ApiCall &call) {
		const auto wait = objects.object_as<WaitRegistration>(call[0]);
		if (!wait || !wait->instance)
			return;
		wait->active = false;
		if (wait->handle)
			objects.close(std::exchange(wait->handle, 0));
		registrations->erase(std::remove(registrations->begin(), registrations->end(), wait), registrations->end());
		objects.close(call[0]);
	});

	// Timer queues: the same pump starts each due timer's callback on a new guest thread, with TRUE for a timer that ran out; a timer
	// whose callback still runs is not started again. Deleting timers can name an event that is set once their callbacks have returned.
	struct TimerState {
		std::vector<std::shared_ptr<QueueTimer>> timers;
		std::vector<std::pair<std::vector<std::shared_ptr<QueueTimer>>, uint64_t>> completions;
	};
	auto timer_state = std::make_shared<TimerState>();
	const auto finished = [](const std::shared_ptr<QueueTimer> &timer) { return !timer->running || timer->running->state == GuestThread::State::done; };
	threads.add_pump([timer_state, &objects, &threads, finished] {
		const auto now = std::chrono::steady_clock::now();
		std::erase_if(timer_state->timers, [](const auto &timer) { return timer->closed; });
		for (const auto &timer : timer_state->timers) {
			if (!timer->active || now < timer->deadline || !finished(timer))
				continue;
			if (timer->multimedia && (timer->flags & 0x30)) {
				objects.set_event(timer->callback, true);
				if (timer->flags & 0x20)
					objects.set_event(timer->callback, false);
				if (!timer->period)
					timer->active = false;
				else
					timer->deadline = std::max(timer->deadline + std::chrono::milliseconds(timer->period), now);
				continue;
			}
			const auto thread = threads.create(timer->callback, timer->parameter, 1024 * 1024, false);
			if (timer->multimedia)
				thread->arguments = {timer->multimedia, 0, timer->parameter, 0, 0};
			else if (timer->instance)
				thread->arguments = {timer->instance, timer->parameter, timer->handle};
			else
				thread->arguments = {timer->parameter, 1};
			timer->running = thread;
			if (!timer->period || (timer->flags & 0x8))
				timer->active = false;
			else
				timer->deadline = std::max(timer->deadline + std::chrono::milliseconds(timer->period), now);
		}
		auto &completions = timer_state->completions;
		for (auto at = completions.begin(); at != completions.end();)
			if (std::all_of(at->first.begin(), at->first.end(), finished)) {
				objects.set_event(at->second, true);
				at = completions.erase(at);
			} else {
				++at;
			}
	});
	threads.add_external([timer_state] {
		return !timer_state->completions.empty() ||
			std::any_of(timer_state->timers.begin(), timer_state->timers.end(), [](const auto &timer) { return timer->active; });
	});
	// Stops timers and reports how their running callbacks end: INVALID_HANDLE_VALUE waits for them, an event is set after them, and with
	// no event a callback still running fails the call with ERROR_IO_PENDING although the timers are gone.
	const auto stop_timers = [timer_state, &threads, finished](ApiCall &call, std::vector<std::shared_ptr<QueueTimer>> stopped, uint64_t completion) {
		for (const auto &timer : stopped) {
			timer->active = false;
			std::erase(timer_state->timers, timer);
		}
		const bool running = !std::all_of(stopped.begin(), stopped.end(), finished);
		if (completion == UINT64_MAX || completion == 0xffffffffULL) {
			threads.block([stopped, finished] { return std::all_of(stopped.begin(), stopped.end(), finished); }, std::nullopt);
		} else if (completion) {
			timer_state->completions.emplace_back(std::move(stopped), completion);
		} else if (running) {
			call.fail(997);
			return;
		}
		call.ret(1);
	};
	registry.add("CreateTimerQueue", 0, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<TimerQueue>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("CreateTimerQueueTimer", 7, [&objects, timer_state](ApiCall &call) {
		if (!call[0] || !call[2]) {
			call.fail(87, 0);
			return;
		}
		std::shared_ptr<TimerQueue> queue;
		if (call[1] && !(queue = objects.object_as<TimerQueue>(call[1]))) {
			call.fail(6, 0);
			return;
		}
		auto timer = std::make_shared<QueueTimer>();
		timer->callback = call[2];
		timer->parameter = call[3];
		timer->period = call.u32(5);
		timer->flags = call.u32(6);
		timer->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(call.u32(4));
		const auto made = objects.add_object(timer);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		timer->handle = made.value;
		if (queue)
			queue->timers.push_back(timer);
		timer_state->timers.push_back(timer);
		call.store_pointer(call[0], made.value);
		call.ret(1);
	});
	// Multimedia timers: timeSetEvent runs a callback once or periodically after a delay in milliseconds, through the timer pump; the
	// timer's number, never 0, is what timeKillEvent takes.
	auto multimedia = std::make_shared<std::map<uint32_t, std::shared_ptr<QueueTimer>>>();
	registry.add("timeSetEvent", 5, [timer_state, multimedia](ApiCall &call) {
		if (!call[2] || call.u32(0) == 0) {
			call.ret(0);
			return;
		}
		static uint32_t next = 1;
		auto timer = std::make_shared<QueueTimer>();
		timer->multimedia = next++;
		timer->callback = call[2];
		timer->parameter = call[3];
		timer->flags = call.u32(4);
		timer->period = (timer->flags & 1) ? call.u32(0) : 0;
		timer->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(call.u32(0));
		timer_state->timers.push_back(timer);
		(*multimedia)[timer->multimedia] = timer;
		call.ret(timer->multimedia);
	});
	registry.add("timeKillEvent", 1, [timer_state, multimedia, &threads, finished](ApiCall &call) {
		const auto found = multimedia->find(call.u32(0));
		if (found == multimedia->end()) {
			call.ret(97);
			return;
		}
		const auto timer = found->second;
		multimedia->erase(found);
		timer->active = false;
		std::erase(timer_state->timers, timer);
		// TIME_KILL_SYNCHRONOUS: the call returns once a running callback has.
		if ((timer->flags & 0x100) && !finished(timer))
			threads.block([timer, finished] { return finished(timer); }, std::nullopt);
		call.ret(0);
	});
	registry.add("ChangeTimerQueueTimer", 4, [&objects](ApiCall &call) {
		const auto timer = objects.object_as<QueueTimer>(call[1]);
		if (!timer) {
			call.fail(6);
			return;
		}
		timer->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(call.u32(2));
		timer->period = call.u32(3);
		call.ret(1);
	});
	const auto delete_timer = [&objects, stop_timers](ApiCall &call, uint64_t completion) {
		const auto timer = objects.object_as<QueueTimer>(call[1]);
		if (!timer) {
			call.fail(6);
			return;
		}
		if (const auto queue = objects.object_as<TimerQueue>(call[0]))
			std::erase(queue->timers, timer);
		objects.close(call[1]);
		stop_timers(call, {timer}, completion);
	};
	registry.add("DeleteTimerQueueTimer", 3, [delete_timer](ApiCall &call) { delete_timer(call, call[2]); });
	registry.add("CancelTimerQueueTimer", 2, [delete_timer](ApiCall &call) { delete_timer(call, 0); });
	const auto delete_queue = [&objects, stop_timers](ApiCall &call, uint64_t completion) {
		const auto queue = objects.object_as<TimerQueue>(call[0]);
		if (!queue) {
			call.fail(6);
			return;
		}
		auto timers = std::move(queue->timers);
		for (const auto &timer : timers)
			objects.close(timer->handle);
		objects.close(call[0]);
		stop_timers(call, std::move(timers), completion);
	};
	registry.add("DeleteTimerQueueEx", 2, [delete_queue](ApiCall &call) { delete_queue(call, call[1]); });
	registry.add("DeleteTimerQueue", 1, [delete_queue](ApiCall &call) { delete_queue(call, 0); });

	// Thread pool timers share the pump of the timer queues. Setting one replaces its due time and period, a null due time stops it, and
	// callbacks already started run on; closing it stops it and frees it once its callback has returned.
	registry.add("CreateThreadpoolTimer", 3, [&objects, &context, timer_state](ApiCall &call) {
		if (!call[0]) {
			call.fail(87, 0);
			return;
		}
		auto timer = std::make_shared<QueueTimer>();
		timer->callback = call[0];
		timer->parameter = call[1];
		timer->active = false;
		// TP_CALLBACK_INSTANCE is opaque to callbacks, so a block of the process stands in for it.
		timer->instance = context.allocator.allocate(64);
		const auto made = objects.add_object(timer);
		if (made.status || !timer->instance) {
			call.fail(8, 0);
			return;
		}
		timer->handle = made.value;
		timer_state->timers.push_back(timer);
		// TP_CALLBACK_ENVIRON: the version, then the pool and the cleanup group as pointers.
		if (call[2])
			if (const auto group = objects.object_as<CleanupGroupObject>(call.load_pointer(call[2] + 2 * call.pointer_width())))
				group->members.push_back(made.value);
		call.ret(made.value);
	});
	const auto set_pool_timer = [&objects](ApiCall &call) -> std::shared_ptr<QueueTimer> {
		const auto timer = objects.object_as<QueueTimer>(call[0]);
		if (!timer || !timer->instance)
			return nullptr;
		if (!call[1]) {
			timer->active = false;
			return timer;
		}
		timer->deadline = pool_due_time(call.load<int64_t>(call[1]));
		timer->period = call.u32(2);
		timer->active = true;
		return timer;
	};
	registry.add("SetThreadpoolTimer", 4, [set_pool_timer](ApiCall &call) {
		set_pool_timer(call);
	});
	// The Ex form reports whether the timer was set before, so a caller knows it took back a callback that was still to come.
	registry.add("SetThreadpoolTimerEx", 4, [&objects, set_pool_timer](ApiCall &call) {
		const auto timer = objects.object_as<QueueTimer>(call[0]);
		const bool was_set = timer && timer->instance && timer->active;
		set_pool_timer(call);
		call.ret(was_set ? 1 : 0);
	});
	registry.add("IsThreadpoolTimerSet", 1, [&objects](ApiCall &call) {
		const auto timer = objects.object_as<QueueTimer>(call[0]);
		call.ret(timer && timer->instance && timer->active ? 1 : 0);
	});
	// A callback starts as soon as its timer is due, so none is ever queued to cancel; the wait is for the one that runs.
	registry.add("WaitForThreadpoolTimerCallbacks", 2, [&objects, &threads, finished](ApiCall &call) {
		const auto timer = objects.object_as<QueueTimer>(call[0]);
		if (!timer || finished(timer))
			return;
		threads.block([timer, finished] { return finished(timer); }, std::nullopt);
	});
	registry.add("CloseThreadpoolTimer", 1, [&objects](ApiCall &call) {
		const auto timer = objects.object_as<QueueTimer>(call[0]);
		if (!timer || !timer->instance)
			return;
		timer->active = false;
		timer->closed = true;
		objects.close(call[0]);
	});
}

}
