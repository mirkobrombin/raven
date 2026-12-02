#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <span>
#include <iterator>
#include <utility>
#include <cstdint>
#include <vector>

#include "inherit.h"

namespace raven {

// Base of the objects held by the kernel handle table.
class KernelObject {
public:
	virtual ~KernelObject() = default;
	// Waiting: 1 when a wait by the given thread would succeed now, 0 when it would block, -1 for objects that cannot be waited on.
	virtual int signaled(uint32_t thread) const { (void)thread; return -1; }
	// Runs when a wait succeeds: auto-reset events clear, mutexes change owner, semaphores count down.
	virtual void consume(uint32_t thread) { (void)thread; }
	// Takes what a satisfied wait takes, and says whether it still could: an object shared with other processes can lose it to one of them
	// between the check and the take.
	virtual bool try_consume(uint32_t thread) { consume(thread); return true; }
	// Sets or clears an event that lives in this object; the previous state, or -1 when the object is no event.
	virtual int set_state(bool signaled) { (void)signaled; return -1; }
	// Describes the object for a process that inherits it; false for objects that cannot be handed to another process.
	virtual bool describe(InheritedHandle &record) const { (void)record; return false; }
	// The name of the object's type in the object manager (NtQueryObject); empty for objects Windows has no type for.
	virtual std::u16string_view type_name() const { return {}; }
	virtual std::u16string_view object_name() const { return {}; }
	// The access a new handle to the object holds when nothing narrower is asked for.
	virtual uint32_t default_access() const { return 0x1f0003; }
	// When the object turns signaled by itself, as a timer does at its due time; a waiter wakes then to look again.
	virtual std::optional<std::chrono::steady_clock::time_point> wakes_at() const { return std::nullopt; }
	// For an object other processes share: a word of the memory they share that changes, and is woken with a futex, whenever the object
	// may have turned signaled. A wait on such objects alone sleeps on their words (see wait_words in shared_file.h).
	virtual std::atomic<uint32_t> *wait_word() const { return nullptr; }
	// For a semaphore whose count the process's table of waits keeps (kernel_waits.h): its object there, which may be released from any
	// host thread. 0 for every other object.
	virtual uint32_t table_semaphore() const { return 0; }
	// The same for a mutex the table keeps.
	virtual uint32_t table_mutex() const { return 0; }
	// Objects that act when their last handle is closed say so here, and only they are looked for among the other handles then;
	// last_handle_closed runs once that last handle is gone, as a completion port ends the waits on it.
	virtual bool watches_last_handle() const { return false; }
	virtual void last_handle_closed() {}
	// Whether the object may go with its last handle on a host thread that does not hold the runtime's turn: what it releases then
	// (its place in the process's table of waits, memory it maps, its descriptor) answers to no state the turn guards.
	virtual bool closes_beside() const { return false; }

	// The guest works some objects itself, with its own ioctls on their ntsync objects (guest_events.h): a new descriptor of the object for
	// that, which the caller closes, or -1 for an object the guest cannot work. Whether it is of a kind the guest works at all is cheaper
	// to ask.
	virtual int guest_descriptor() const { return -1; }
	virtual bool guest_workable() const { return false; }
	// Whether the guest may work the object itself: it never left the process's table and nothing holds it back. Atomics alone, so the
	// guest events table may ask under its own lock.
	bool guest_may_work() const
	{
		return !guest_gone.load(std::memory_order_acquire) && !guest_holds.load(std::memory_order_acquire);
	}
	// Holds the object back from the guest while the runtime looks at a wait for it by itself, and lets it go again.
	void hold_from_guest();
	void give_back_to_guest();
	// Whether the object was offered to the guest already (NativeObjects::offer_to_guest): a call answered beside the turn, which cannot
	// hand the guest a descriptor, leaves the first one to the turn, which offers it. An object held back meanwhile is offered again once
	// let go (give_back_to_guest).
	bool offer_due() const;
	void offering() { offer_tried.store(true, std::memory_order_release); }

	// What waits for the object to turn signaled runs the moment it does, before a waiter can take the state again: a wait completion
	// packet tied to an ALPC port would otherwise miss a message received right after it came. Objects that call signaled_now when they
	// turn signaled get that; the rest are looked at again after calls. A watcher returns true once it is done with. Runs under the turn.
	void watch_signal(std::function<bool()> watcher) { signal_watchers.push_back(std::move(watcher)); }
	void signaled_now()
	{
		auto watchers = std::exchange(signal_watchers, {});
		std::erase_if(watchers, [](const auto &watcher) { return watcher(); });
		watchers.insert(watchers.end(), std::make_move_iterator(signal_watchers.begin()), std::make_move_iterator(signal_watchers.end()));
		signal_watchers = std::move(watchers);
	}

protected:
	// Set once the object left the process's table, where the guest's ioctls would no longer reach it.
	mutable std::atomic<bool> guest_gone{false};

private:
	std::vector<std::function<bool()>> signal_watchers;
	std::atomic<uint32_t> guest_holds{0};
	std::atomic<bool> offer_tried{false};
};

class NativeObjects;
class EventObject;
// Rebuilds the handles a creator passed on, each under the value it had there.
void adopt_inherited(NativeObjects &objects, const std::vector<InheritedHandle> &handles);
// The object a handle description stands for, built around its descriptor; null for a kind that cannot be handed over.
std::shared_ptr<KernelObject> object_from_record(const InheritedHandle &record);

// A handle value held for something another part of the runtime owns, such as an open registry key; closing the handle tells the owner.
class ReservedObject : public KernelObject {
public:
	// The runtime reserves handles for registry keys only.
	std::u16string_view type_name() const override { return u"Key"; }
	std::function<void(uint64_t)> on_close;
};

struct NativeObjectResult {
	uint64_t value = 0;
	uint32_t status = 0;
	bool runtime_timeout = false;
};

// Process handle identities refer to shared object state, rather than copying it.
class NativeObjects {
public:
	explicit NativeObjects(size_t limit = 10000) : limit(limit) {}
	NativeObjects(const NativeObjects &) = delete;
	NativeObjects &operator=(const NativeObjects &) = delete;
	NativeObjectResult create_event(uint32_t access, uint32_t type, bool signaled);
	// Events that have a name are one object however often they are created or opened: `existed` tells whether the name was taken.
	NativeObjectResult create_named_event(const std::u16string &name, uint32_t access, uint32_t type, bool signaled, bool &existed);
	// A new handle for the named event; the status is 0xc0000034 when no such event is alive.
	NativeObjectResult open_named_event(const std::u16string &name, uint32_t access);
	NativeObjectResult inherit_file(int descriptor);
	// A handle inherit_file made, given another descriptor in place of its own: the same handle now names what that one does.
	uint32_t refresh_file(uint64_t handle, int descriptor);
	// Reads from an inherited standard handle; the value is the byte count, zero at the end of the input.
	NativeObjectResult read_file(uint64_t handle,std::span<uint8_t> into);
	NativeObjectResult file_type(uint64_t handle) const;
	// The host descriptor behind an inherited standard handle, -1 for any other handle.
	int descriptor(uint64_t handle) const;
	NativeObjectResult write_file(uint64_t handle, std::span<const uint8_t> bytes);
	uint32_t close(uint64_t handle);
	// The same for a host thread that does not hold the turn: the status close gives, or nothing when the call needs the turn after all
	// (a handle another process passed on that has not arrived yet, or an object that needs the turn to go, see closes_beside).
	std::optional<uint32_t> close_alone(uint64_t handle);
	// Takes a handle value for an owner outside the table; zero when none is free. Closing it runs `on_close`.
	uint64_t reserve(std::function<void(uint64_t)> on_close);
	// Forgets a reserved handle without telling the owner (the owner closed it first).
	void release_reserved(uint64_t handle);
	// Generic objects share the handle namespace of events and inherited files.
	NativeObjectResult add_object(std::shared_ptr<KernelObject> object);
	std::shared_ptr<KernelObject> object(uint64_t handle) const;
	template<typename T> std::shared_ptr<T> object_as(uint64_t handle) const { return std::dynamic_pointer_cast<T>(object(handle)); }
	// Waiting state of any handle kind (see KernelObject::signaled); -2 when the handle does not exist.
	int signaled(uint64_t handle, uint32_t thread) const;
	// Whether two handles stand for the same object, as NtCompareObjects answers: 0 when they do, STATUS_NOT_SAME_OBJECT when they do
	// not, STATUS_INVALID_HANDLE when either is no handle. The same handle, a pseudo handle included, stands for one object.
	uint32_t compare(uint64_t first, uint64_t second) const;
	// What signaled gives for a handle that cannot be waited for, and 0 for one that can, without looking at its object's state.
	int usable(uint64_t handle) const;
	void consume(uint64_t handle, uint32_t thread);
	// Takes what a satisfied wait takes; false when another process took it first.
	bool try_consume(uint64_t handle, uint32_t thread);
	// Duplicates a handle onto the same object (DuplicateHandle within the process).
	// A new handle to the same object; `access` narrows the rights the copy carries (kept for objects whose rights matter, such as sections).
	NativeObjectResult duplicate(uint64_t handle, std::optional<uint32_t> access = std::nullopt);
	uint32_t access_of(uint64_t handle) const;
	void set_access(uint64_t handle, uint32_t access);
	// Whether a child process created with handle inheritance receives the handle (HANDLE_FLAG_INHERIT).
	void set_inherit(uint64_t handle, bool inherit);
	bool inherit(uint64_t handle) const;
	// The generic object behind a handle and the handles that are inheritable, for process creation.
	std::vector<uint64_t> inheritable() const;
	// Puts an object under a handle value that another process chose; false when the value is taken.
	bool adopt(uint64_t handle, std::shared_ptr<KernelObject> object, bool inherit);
	// Process requests share the handle channel, but the process owner validates and serves them.
	std::function<InheritedHandle(const InheritedHandle &)> process_request;
	NativeObjectResult set_event(uint64_t handle, bool signaled);
	// Lets the guest set and reset the event a handle names with its own ioctls from now on (guest_events.h), when the process has a
	// guest events table, the handle may change the event's state and nothing holds the event back.
	void offer_to_guest(uint64_t handle);
	// For a call answered beside the others, outside the runtime's turn: the event of this process the handle gives the access to (to
	// set it, unless asked otherwise); nothing when the call needs the runtime (any other handle, or an error to report).
	std::shared_ptr<EventObject> event_alone(uint64_t handle, uint32_t access = 2) const;
	// The object behind a handle of this process that grants `access`, for a host thread that does not hold the turn; null otherwise.
	std::shared_ptr<KernelObject> object_alone(uint64_t handle, uint32_t access) const;
	NativeObjectResult query_event(uint64_t handle);
	// The same for an event event_alone finds, without the turn.
	std::optional<uint64_t> query_event_alone(uint64_t handle) const;
	// The object manager type of the object behind a handle; nullopt when the handle does not exist.
	std::optional<std::u16string> type_name(uint64_t handle) const;
	NativeObjectResult wait(uint64_t handle, std::optional<int64_t> timeout,
		std::chrono::steady_clock::time_point deadline);
	size_t count() const;
	std::vector<uint64_t> values() const;
	size_t waiting(uint64_t handle) const;

private:
	struct File {
		int descriptor;
		uint32_t type;
		File(int descriptor,uint32_t type) : descriptor(descriptor),type(type) {}
		~File();
	};
	struct Handle { std::shared_ptr<EventObject> event; uint32_t access; std::shared_ptr<File> file; std::shared_ptr<KernelObject> generic = {}; bool inherit = false; };
	mutable std::mutex mutex;
	// Handles are multiples of four, and Windows leaves the two low bits to the program, which may tag a handle with them (as SNI does
	// an event's): lookups ignore those bits.
	struct UntaggedOrder {
		bool operator()(uint64_t left, uint64_t right) const { return (left & ~uint64_t(3)) < (right & ~uint64_t(3)); }
	};
	std::map<uint64_t,Handle,UntaggedOrder> handles;
	std::map<std::u16string,std::weak_ptr<EventObject>> named_events;
	uint64_t next = 0x100;
	// The next free handle value; the caller holds the mutex. Values that inherited handles occupy are skipped.
	uint64_t take();
	void arrive(uint64_t handle) const;
	static uint64_t event_information(const EventObject &object);
	size_t limit;
	std::pair<std::shared_ptr<EventObject>,uint32_t> event(uint64_t handle, uint32_t access) const;
	std::shared_ptr<File> file(uint64_t handle) const;
};


// What a wait holds: the objects its handles named when it began. A wait on Windows references its objects, so a handle closed while
// a thread waits on it neither fails the wait nor leaves it with nothing to wake it: the wait ends when the object is signaled. A
// worker that closes its own handle on its way out, as one started with _beginthread does, ends the wait of its creator this way.
class WaitedObjects {
public:
	WaitedObjects(NativeObjects &objects, std::span<const uint64_t> handles) : objects(objects), handles(handles.begin(), handles.end()),
		held(handles.size()) {}
	// The state NativeObjects::signaled gives for the handle until the wait has its object, the object's own from then on.
	int signaled(size_t index, uint32_t thread);
	// As NativeObjects::usable, for the handle at `index`.
	int usable(size_t index);
	bool try_consume(size_t index, uint32_t thread);
	void consume(size_t index, uint32_t thread);
	// When the object turns signaled by itself, as a timer does.
	std::optional<std::chrono::steady_clock::time_point> wakes_at(size_t index) const;

private:
	NativeObjects &objects;
	std::vector<uint64_t> handles;
	std::vector<std::shared_ptr<KernelObject>> held;
};
}
