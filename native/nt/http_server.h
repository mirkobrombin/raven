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
