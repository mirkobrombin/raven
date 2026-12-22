#pragma once

#include "completion_port.h"
#include "inherit.h"
#include "objects.h"

#include <array>
#include <cstdint>
#include <memory>
#include <sys/socket.h>
#include <unistd.h>

namespace raven {

// A socket is a host descriptor that stays non-blocking inside Raven: a blocking call waits on the host without stopping other guest
// threads, and whether the guest sees blocking behavior is a property of the object.
class SocketObject : public KernelObject {
public:
	std::u16string_view type_name() const override { return u"File"; }
	explicit SocketObject(int descriptor) : descriptor(descriptor) {}
	~SocketObject() override { ::close(descriptor); }
	int signaled(uint32_t) const override { return 1; }
	// Another process of the prefix, or a child, gets the same connection and the properties that are the socket's own.
	bool describe(InheritedHandle &record) const override
	{
		record.kind = "socket";
		record.descriptor = descriptor;
		record.size = uint64_t(type);
		record.bits = (guest_nonblocking ? 1U : 0U) | (connecting ? 2U : 0U) | (established ? 4U : 0U) | (tcp ? 8U : 0U) | (reuse_address ? 16U : 0U);
		return true;
	}
	int descriptor;
	bool guest_nonblocking = false;
	// Set when the program closed the handle while transfers on it were still pending: they end as aborted.
	bool closed = false;
	// A non-blocking connect is under way: select reports its success as writable and its failure as an exception.
	bool connecting = false;
	// A stream socket seen connected or listening. Before that it reports no network event, as on Windows; the host would call a
	// socket that never connected writable and hung up.
	bool established = false;
	int type = SOCK_STREAM;
	// A TCP socket: its host socket always reuses addresses (see make_socket), and SO_REUSEADDR as the program sets and reads it is
	// kept here.
	bool tcp = false, reuse_address = false;
	std::shared_ptr<CompletionPort> port;
	uint64_t key = 0;
	// SetFileCompletionNotificationModes: no packet for a transfer that finishes at once, and no event set for it.
	bool skip_port_on_success = false, skip_event_on_success = false;
	// WSAEventSelect: the event to set, the network events asked for, the ones that may be reported again, and the ones recorded
	// since the program last enumerated them, with their error codes (WSANETWORKEVENTS order).
	uint64_t select_event = 0;
	uint32_t select_mask = 0, select_enabled = 0, select_recorded = 0;
	// WSAAsyncSelect: the window and message each network event is posted with instead, one message per event as it happens, and the
	// socket handle the message names.
	uint64_t select_window = 0, select_handle = 0;
	uint32_t select_message = 0;
	std::array<int32_t, 10> select_errors{};
	// A connection WSAAccept's condition deferred, taken from the listener but not handed out: the next accept on the listener gives it.
	uint64_t deferred = 0;
};

// The socket another process described, around the descriptor that came with the description.
inline std::shared_ptr<SocketObject> adopt_socket(const InheritedHandle &record)
{
	auto socket = std::make_shared<SocketObject>(record.descriptor);
	socket->type = int(record.size);
	socket->guest_nonblocking = record.bits & 1;
	socket->connecting = record.bits & 2;
	socket->established = record.bits & 4;
	socket->tcp = record.bits & 8;
	socket->reuse_address = record.bits & 16;
	return socket;
}

}
