#pragma once

#include "file_objects.h"
#include "local_socket.h"

#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

struct KernelContext;
class ApiCall;
class ApiRegistry;

// The end of a mailslot that reads. Writers of other processes send to its socket; those of this one put their messages in its list, where
// what the socket holds goes as well, so that a writer waits for no one to read.
class MailslotObject : public FileObject {
public:
	MailslotObject(int descriptor, uint32_t largest, uint32_t timeout, uint32_t flags)
		: FileObject(descriptor, 0x80000000U, false, std::filesystem::path(), std::u16string(), flags), largest(largest), timeout(timeout) {}
	bool describe(InheritedHandle &) const override { return false; }
	bool overlapped() const { return flags & 0x40000000U; }
	// Takes what the socket holds into the list.
	void collect();
	// Zero for messages of any size.
	uint32_t largest;
	uint32_t timeout;
	std::deque<std::vector<uint8_t>> messages;
};

// The end of a mailslot that writes: a mailslot of this process, or the socket of another one's.
class MailslotWriter : public FileObject {
public:
	MailslotWriter(int descriptor, std::weak_ptr<MailslotObject> slot, uint32_t access, uint32_t flags)
		: FileObject(descriptor, access, false, std::filesystem::path(), std::u16string(), flags), slot(std::move(slot)) {}
	bool describe(InheritedHandle &) const override { return false; }
	std::weak_ptr<MailslotObject> slot;
};

struct MailslotState {
	// A read that waits for a message, by the words its outcome goes to.
	struct Waiting {
		std::weak_ptr<MailslotObject> slot;
		uint64_t overlapped = 0;
		bool cancelled = false;
	};
	std::map<std::string, std::weak_ptr<MailslotObject>> slots;
	std::vector<std::shared_ptr<Waiting>> waiting;
};

// CreateFile on \\.\mailslot\name: true when the path names a mailslot, with the call answered.
bool open_mailslot(KernelContext &context, ApiCall &call, std::u16string_view path, uint32_t access, uint32_t flags);
// ReadFile and WriteFile: true when the handle is a mailslot's, with the call answered.
bool transfer_mailslot(KernelContext &context, ApiCall &call, bool reading);
// Whether a cancelled handle had reads that waited, or nothing when it is no mailslot.
std::optional<bool> cancel_mailslot(KernelContext &context, uint64_t handle, uint64_t overlapped);
void register_mailslot_api(ApiRegistry &registry, KernelContext &context);

}
