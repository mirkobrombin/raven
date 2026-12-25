#pragma once

#include "file_objects.h"
#include "kernel_context.h"

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <sys/socket.h>
#include <vector>

// The HTTP server of the system: the ports programs name addresses on, the connections made to them, and the requests, which go to the
// queue of the address that fits them best. httpapi.cpp is the API over it.

namespace raven {

namespace http {

constexpr uint32_t error_invalid_function = 1, error_file_not_found = 2, error_access_denied = 5, error_invalid_handle = 6, error_sharing_violation = 32,
	error_handle_eof = 38, error_not_supported = 50, error_netname_deleted = 64, error_invalid_parameter = 87, error_insufficient_buffer = 122,
	error_already_exists = 183, error_more_data = 234, error_operation_aborted = 995, error_io_pending = 997, error_not_found = 1168,
	error_connection_invalid = 1229, error_revision_mismatch = 1306;

struct Queue;
struct Request;
class Server;

// http://host:port/path/. The hosts + and * stand for every name: the first before the names others gave, the second after them.
struct Prefix {
	bool secure = false;
	std::u16string host;
	uint16_t port = 0;
	// In lower case, with the slash at its end.
	std::u16string path;

	static std::optional<Prefix> parse(std::u16string_view text);
	bool operator==(const Prefix &) const = default;
	// How well the prefix fits, none when it does not: the kind of host first, then the length of the path.
	std::optional<std::pair<int, size_t>> fits(std::u16string_view request_host, uint16_t request_port, std::u16string_view request_path) const;
};

struct Header {
	std::string name, value;
};

// An operation of a program that waits for its outcome, which goes to its OVERLAPPED.
struct Waiting {
	std::weak_ptr<Queue> queue;
	uint64_t overlapped = 0;
	size_t width = 8;
	uint64_t buffer = 0;
	uint32_t size = 0, flags = 0;
	uint64_t request = 0;
};

struct Connection {
	~Connection();
	int descriptor = -1;
	uint64_t id = 0;
	sockaddr_storage peer{}, local{};
	std::vector<uint8_t> input, output;
	// The host watches the socket for input or for room.
	bool reading = false, writing = false;
	// The peer sent its last byte; the connection is gone; it goes once everything is sent.
	bool ended = false, broken = false, closing = false;
	std::shared_ptr<Request> request;
	std::vector<Waiting> leaving, draining;
};

struct Request {
	uint64_t id = 0, url_context = 0;
	std::shared_ptr<Connection> connection;
	std::string verb, url;
	uint16_t major = 1, minor = 1;
	std::vector<Header> headers;
	// The host and the path of the address, the path without escapes, and the query with its question mark.
	std::u16string host, path, query;
	std::vector<uint8_t> body;
	uint64_t received = 0, left = 0;
	bool chunked = false, chunk_ended = false, complete = false, keep = false, expects = false;
	// What the program sent: its head, everything, and whether the length of the body is known to the peer.
	bool answered = false, finished = false, until_close = false, raw = false;
	// The last chunk of its body came, and trailers may follow.
	bool trailing = false;
	std::vector<Waiting> readers;

	const std::string *header(std::string_view name) const;
};

// The queue of a program: a handle of the kind of a file, whose operations complete as those of files do.
struct Queue : public FileObject, public std::enable_shared_from_this<Queue> {
	explicit Queue(Server &server, bool second) : FileObject(-1, 0xc0000000U, false, std::filesystem::path(), std::u16string(), 0x40000000U), server(server), second(second) {}
	bool cancel(uint64_t overlapped) override;
	bool watches_last_handle() const override { return true; }
	void last_handle_closed() override;
	bool describe(InheritedHandle &) const override { return false; }
	Server &server;
	// Made by the second version of the API, whose requests are longer.
	const bool second;
	bool stopped = false;
	std::deque<std::shared_ptr<Request>> arrived;
	std::map<uint64_t, std::shared_ptr<Request>> given;
	std::vector<Waiting> readers;
};

struct Outcome {
	uint32_t error = 0;
	uint64_t bytes = 0;
};

class Server {
public:
	explicit Server(KernelContext &context) : context(context) {}

	struct Address {
		Prefix prefix;
		uint64_t group = 0, url_context = 0;
		std::weak_ptr<Queue> queue;
	};
	// The queue of the addresses of a group, and whether it answers.
	struct Group {
		uint64_t session = 0;
		std::weak_ptr<Queue> queue;
		bool active = true;
	};
	uint32_t add(Address address);
	uint32_t remove(const Prefix &prefix, uint64_t group, const Queue *queue);
	void remove_group(uint64_t group);

	// Hands the next request, or the one named, to a program; nothing while there is none.
	std::optional<Outcome> receive(Queue &queue, const Waiting &into);
	std::optional<Outcome> read_body(Request &request, const Waiting &into);
	// Sends bytes of an answer; the last ones end it.
	uint32_t send(Request &request, std::span<const uint8_t> bytes, bool last, bool disconnect);
	// Goes on with a connection whose program took some of what waited for it.
	void resume(const std::shared_ptr<Connection> &connection);
	void drop(const std::shared_ptr<Connection> &connection);
	void stop(Queue &queue);
	void finish(const Waiting &waiting, Outcome outcome);
	std::shared_ptr<Connection> connection(uint64_t id) const;

	KernelContext &context;
	std::map<uint64_t, Group> groups;
	std::map<uint64_t, bool> sessions;
	std::map<std::u16string, std::vector<uint8_t>> fragments;
	uint64_t last_id = 0xfe00000000000000ULL;

private:
	struct Listener {
		std::vector<int> descriptors;
		bool everywhere = false;
		std::shared_ptr<bool> open;
	};
	uint32_t listen(uint16_t port);
	void close(Listener &listener);
	bool accept(int descriptor, bool secure);
	void watch(const std::shared_ptr<Connection> &connection);
	void read(const std::shared_ptr<Connection> &connection);
	void write(const std::shared_ptr<Connection> &connection);
	// Goes on with what a connection has received: the body of its request, or the next one.
	void advance(const std::shared_ptr<Connection> &connection);
	bool parse(const std::shared_ptr<Connection> &connection);
	void take_body(Connection &connection, Request &request);
	void route(const std::shared_ptr<Request> &request);
	void refuse(Connection &connection, int status, std::string_view reason, std::string_view text);
	void answer_readers(Request &request);

	std::vector<Address> addresses;
	std::map<uint16_t, Listener> listeners;
	std::map<uint64_t, std::shared_ptr<Connection>> connections;
};

// The number of a verb in HTTP_VERB, 1 for one it does not have.
uint32_t verb_number(std::string_view verb);
// The names of the headers in the order of HTTP_HEADER_ID, of requests or of responses.
std::span<const std::string_view> known_headers(bool response);
std::string date_text();

}

}
