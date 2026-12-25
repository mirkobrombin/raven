#include "argument_cursor.h"
#include "child_process.h"
#include "http_server.h"
#include "pipe.h"
#include "registry.h"
#include "text.h"
#include "threads.h"

#include <algorithm>
#include <cstring>
#include <netinet/in.h>
#include <unistd.h>

namespace raven {

namespace {

using namespace http;

constexpr uint64_t machine_root = 0x80000002ULL;
constexpr uint32_t receive_copies_body = 1, more_body = 1, send_disconnects = 1, send_more = 2, status_pending = 0x103;

// A structure of the program's width and the data it points to, put together here and written whole.
class Block {
public:
	Block(uint64_t address, size_t width, size_t size) : address(address), width(width), bytes(size) {}
	template<typename T> void put(T value) { place(&value, sizeof value, sizeof value); }
	void pointer(uint64_t value) { place(&value, width, width); }
	// Data after everything there is, by its address in the program.
	uint64_t data(const void *from, size_t size, size_t alignment = 1)
	{
		bytes.resize((bytes.size() + alignment - 1) / alignment * alignment);
		const auto where = address + bytes.size();
		bytes.insert(bytes.end(), static_cast<const uint8_t *>(from), static_cast<const uint8_t *>(from) + size);
		return where;
	}
	uint64_t text(std::string_view text)
	{
		const auto where = data(text.data(), text.size());
		bytes.push_back(0);
		return where;
	}
	uint64_t text(std::u16string_view text)
	{
		const char16_t end = 0;
		const auto where = data(text.data(), text.size() * 2, 2);
		data(&end, 2);
		return where;
	}

	const uint64_t address;
	const size_t width;
	std::vector<uint8_t> bytes;
	size_t at = 0;

private:
	void place(const void *value, size_t size, size_t alignment)
	{
		at = (at + alignment - 1) / alignment * alignment;
		std::memcpy(bytes.data() + at, value, size);
		at += size;
	}
};

// HTTP_REQUEST_V1 ends where its 64-bit members let it, and the second version adds two members.
size_t request_size(size_t width, bool second)
{
	return width == 8 ? (second ? 864 : 848) : second ? 472 : 464;
}

uint64_t socket_address(Block &block, const sockaddr_storage &address)
{
	constexpr uint16_t windows_inet6 = 23;
	std::vector<uint8_t> bytes(address.ss_family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in));
	std::memcpy(bytes.data(), &address, bytes.size());
	const uint16_t family = address.ss_family == AF_INET6 ? windows_inet6 : uint16_t(AF_INET);
	std::memcpy(bytes.data(), &family, sizeof family);
	return block.data(bytes.data(), bytes.size(), 8);
}

// The host a request names with its port, which stands in the whole address in any case.
std::u16string whole_host(const Request &request)
{
	auto host = request.host;
	const auto colon = host.rfind(u':');
	if (colon == host.npos || host.find(u']', colon) != host.npos) {
		const auto &local = request.connection->local;
		const auto port = ntohs(local.ss_family == AF_INET6 ? reinterpret_cast<const sockaddr_in6 &>(local).sin6_port : reinterpret_cast<const sockaddr_in &>(local).sin_port);
		host += u':';
		host += from_utf8(std::to_string(port));
	}
	return host;
}

void put_headers(Block &block, const Request &request)
{
	const auto names = known_headers(false);
	std::vector<const Header *> known(names.size()), unknown;
	for (const auto &header : request.headers) {
		const auto found = std::find_if(names.begin(), names.end(), [&](std::string_view name) {
			return name.size() == header.name.size() && std::equal(name.begin(), name.end(), header.name.begin(), [](char one, char other) {
				return (one | 0x20) == (other | 0x20);
			});
		});
		if (found == names.end())
			unknown.push_back(&header);
		else
			known[size_t(found - names.begin())] = &header;
	}
	uint64_t list = 0;
	if (!unknown.empty()) {
		std::vector<uint8_t> records;
		std::vector<std::pair<uint64_t, uint64_t>> places;
		for (const auto *header : unknown)
			places.emplace_back(block.text(header->name), block.text(header->value));
		for (size_t index = 0; index < unknown.size(); ++index) {
			const uint16_t sizes[2] = {uint16_t(unknown[index]->name.size()), uint16_t(unknown[index]->value.size())};
			const auto start = records.size();
			records.resize(start + 3 * block.width);
			std::memcpy(records.data() + start, sizes, sizeof sizes);
			std::memcpy(records.data() + start + block.width, &places[index].first, block.width);
			std::memcpy(records.data() + start + 2 * block.width, &places[index].second, block.width);
		}
		list = block.data(records.data(), records.size(), 8);
	}
	block.put(uint16_t(unknown.size()));
	block.pointer(list);
	block.put(uint16_t(0));
	block.pointer(0);
	for (const auto *header : known) {
		block.put(uint16_t(header ? header->value.size() : 0));
		block.pointer(header ? block.text(header->value) : 0);
	}
}

// HTTP_REQUEST and what it points to. The place of its body, when it is to be there, is at the end.
Block describe(const Request &request, uint64_t address, size_t width, bool second)
{
	Block block(address, width, request_size(width, second));
	const auto host = whole_host(request);
	const auto scheme = std::u16string(u"http://");
	const auto whole = scheme + host + request.path + request.query;
	const auto verb = verb_number(request.verb);
	block.put(uint32_t(request.body.empty() && request.complete ? 0 : more_body));
	block.put(request.connection->id);
	block.put(request.id);
	block.put(request.url_context);
	block.put(request.major);
	block.put(request.minor);
	block.put(verb);
	block.put(uint16_t(verb == 1 ? request.verb.size() : 0));
	block.put(uint16_t(request.url.size()));
	block.pointer(verb == 1 ? block.text(request.verb) : 0);
	block.pointer(block.text(request.url));
	const auto url = block.text(whole), path = url + 2 * (scheme.size() + host.size());
	for (const auto size : {whole.size(), host.size(), request.path.size(), request.query.size()})
		block.put(uint16_t(size * 2));
	block.pointer(url);
	block.pointer(url + 2 * scheme.size());
	block.pointer(path);
	block.pointer(request.query.empty() ? 0 : path + 2 * request.path.size());
	block.pointer(socket_address(block, request.connection->peer));
	block.pointer(socket_address(block, request.connection->local));
	put_headers(block, request);
	block.put(request.received);
	return block;
}

}

std::optional<http::Outcome> http::Server::receive(Queue &queue, const Waiting &into)
{
	std::shared_ptr<Request> request;
	if (into.request) {
		const auto found = queue.given.find(into.request);
		if (found == queue.given.end())
			return Outcome{error_connection_invalid, 0};
		request = found->second;
	} else {
		if (queue.arrived.empty())
			return std::nullopt;
		request = queue.arrived.front();
		queue.arrived.pop_front();
		queue.given.emplace(request->id, request);
	}
	auto block = describe(*request, into.buffer, into.width, queue.second);
	if (block.bytes.size() > into.size) {
		// Only what names the request is there, for the next try with the room it asks for.
		Block head(into.buffer, into.width, request_size(into.width, queue.second));
		head.put(uint32_t(0));
		head.put(request->connection->id);
		head.put(request->id);
		context.process.write_memory(into.buffer, head.bytes);
		return Outcome{error_more_data, block.bytes.size()};
	}
	constexpr size_t chunk_size = 32;
	const auto start = (block.bytes.size() + 7) / 8 * 8;
	uint64_t chunk = 0;
	if ((into.flags & receive_copies_body) && !request->body.empty() && into.size > start + chunk_size) {
		const auto size = std::min<size_t>(request->body.size(), into.size - start - chunk_size);
		Block about(into.buffer + start, into.width, chunk_size);
		about.put(uint32_t(0));
		about.at = 8;
		about.pointer(into.buffer + start + chunk_size);
		about.put(uint32_t(size));
		chunk = block.data(about.bytes.data(), about.bytes.size(), 8);
		block.data(request->body.data(), size);
		request->body.erase(request->body.begin(), request->body.begin() + ptrdiff_t(size));
		const uint32_t flags = request->body.empty() && request->complete ? 0 : more_body;
		std::memcpy(block.bytes.data(), &flags, sizeof flags);
	}
	block.put(uint16_t(chunk ? 1 : 0));
	block.pointer(chunk);
	context.process.write_memory(into.buffer, block.bytes);
	return Outcome{0, block.bytes.size()};
}

namespace {

// An answer of a program as it goes over the wire.
class Answer {
public:
	Answer(ApiCall &call, Server &server, Request &request) : call(call), server(server), request(request), width(call.pointer_width()) {}
	// The error of what the program gave, zero when it was fine.
	uint32_t head(uint64_t address, uint32_t flags, bool second);
	uint32_t chunks(uint32_t count, uint64_t list);

	std::vector<uint8_t> bytes, body;

private:
	uint32_t from_file(uint64_t record);

	ApiCall &call;
	Server &server;
	Request &request;
	const size_t width;
};

uint32_t Answer::from_file(uint64_t record)
{
	constexpr uint64_t to_end = UINT64_MAX, largest = uint64_t(1) << 31;
	const auto file = server.context.objects.object_as<FileObject>(call.load_pointer(record + 24));
	auto start = call.load<uint64_t>(record + 8), size = call.load<uint64_t>(record + 16);
	if (!file || file->descriptor < 0)
		return error_invalid_handle;
	const auto end = uint64_t(::lseek(file->descriptor, 0, SEEK_CUR));
	const auto whole = ::lseek(file->descriptor, 0, SEEK_END);
	::lseek(file->descriptor, off_t(end), SEEK_SET);
	if (whole < 0 || start > uint64_t(whole))
		return error_invalid_parameter;
	if (size == to_end || size > uint64_t(whole) - start)
		size = uint64_t(whole) - start;
	if (size > largest)
		return error_not_supported;
	const auto before = body.size();
	body.resize(before + size);
	for (uint64_t done = 0; done < size;) {
		const auto got = ::pread(file->descriptor, body.data() + before + done, size - done, off_t(start + done));
		if (got <= 0)
			return error_netname_deleted;
		done += uint64_t(got);
	}
	return 0;
}

uint32_t Answer::chunks(uint32_t count, uint64_t list)
{
	constexpr size_t chunk_size = 32;
	for (uint32_t index = 0; index < count; ++index) {
		const auto record = list + index * chunk_size;
		const auto type = call.load<uint32_t>(record);
		uint32_t error = 0;
		if (type == 0) {
			const auto from = call.load_pointer(record + 8);
			const auto size = call.load<uint32_t>(record + 8 + width);
			const auto part = size ? call.read(from, size) : std::vector<uint8_t>();
			body.insert(body.end(), part.begin(), part.end());
		} else if (type == 1) {
			error = from_file(record);
		} else if (type == 2 || type == 3) {
			// A fragment of the cache by its name, whose length only the first kind gives.
			auto name = call.wide(call.load_pointer(record + 8 + (type == 2 ? width : 0)), 32768);
			if (type == 2)
				name.resize(std::min<size_t>(name.size(), call.load<uint16_t>(record + 8) / 2));
			const auto found = server.fragments.find(name);
			if (found == server.fragments.end())
				error = error_file_not_found;
			else
				body.insert(body.end(), found->second.begin(), found->second.end());
		} else {
			error = error_invalid_parameter;
		}
		if (error)
			return error;
	}
	return 0;
}

uint32_t Answer::head(uint64_t address, uint32_t flags, bool second)
{
	enum { server_header = 26, date_header = 2, length_header = 11, coding_header = 6, connection_header = 1 };
	const auto names = known_headers(true);
	const auto status = call.load<uint16_t>(address + 8), reason_size = call.load<uint16_t>(address + 10);
	size_t at = 12 + (width == 8 ? 4 : 0);
	const auto next = [&](size_t size) {
		at = (at + size - 1) / size * size;
		const auto value = size == 2 ? uint64_t(call.load<uint16_t>(address + at)) : call.load_pointer(address + at);
		at += size;
		return value;
	};
	const auto text = [&](uint64_t from, size_t size) {
		const auto part = from && size ? call.read(from, size) : std::vector<uint8_t>();
		return std::string(part.begin(), part.end());
	};
	if (status < 100 || status > 999)
		return error_invalid_parameter;
	const auto reason = text(next(width), reason_size);
	std::string lines;
	std::vector<bool> given(names.size());
	const auto line = [&](std::string_view name, std::string_view value) { lines += std::string(name) + ": " + std::string(value) + "\r\n"; };
	const auto unknown_count = next(2), unknown = next(width);
	next(2);
	next(width);
	std::string connection;
	for (size_t index = 0; index < names.size(); ++index) {
		const auto size = next(2), from = next(width);
		given[index] = size != 0;
		if (size && index == connection_header)
			connection = text(from, size);
		if (size)
			line(names[index], text(from, size));
	}
	for (uint64_t index = 0; index < unknown_count; ++index) {
		const auto record = unknown + index * 3 * width;
		line(text(call.load_pointer(record + width), call.load<uint16_t>(record)), text(call.load_pointer(record + 2 * width), call.load<uint16_t>(record + 2)));
	}
	const auto count = next(2), list = next(width);
	if (const auto error = chunks(uint32_t(count), list))
		return error;
	if (second) {
		// Headers given more than once, as the cookies of an answer are.
		at = (at + 7) / 8 * 8;
		const auto infos = next(2), records = next(width);
		for (uint64_t index = 0; index < infos; ++index) {
			const auto record = records + index * (8 + width);
			if (call.load<uint32_t>(record))
				continue;
			const auto many = call.load_pointer(record + 8);
			const auto id = call.load<uint32_t>(many);
			const auto values = call.load<uint16_t>(many + 8);
			const auto headers = call.load_pointer(many + 8 + width);
			for (uint32_t value = 0; id < names.size() && value < values; ++value)
				line(names[id], text(call.load_pointer(headers + value * 2 * width + width), call.load<uint16_t>(headers + value * 2 * width)));
			if (id < names.size() && values)
				given[id] = true;
		}
	}
	const bool more = flags & send_more, bare = status < 200 || status == 204 || status == 304;
	if (!given[server_header])
		line("Server", "Microsoft-HTTPAPI/2.0");
	if (!given[date_header])
		line("Date", date_text());
	if (!given[length_header] && !given[coding_header] && !bare) {
		if (more)
			request.until_close = true;
		else
			line("Content-Length", std::to_string(body.size()));
	}
	if (request.until_close || (flags & send_disconnects))
		request.keep = false;
	if (connection.find("lose") != connection.npos)
		request.keep = false;
	else if (!request.keep && !given[connection_header] && status != 101)
		line("Connection", "close");
	if (status == 101)
		request.raw = true;
	const auto whole = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n" + lines + "\r\n";
	bytes.assign(whole.begin(), whole.end());
	return 0;
}

// ---- operations of a queue ----

uint64_t event_of(ApiCall &call, uint64_t overlapped)
{
	return call.load_pointer(overlapped + 2 * call.pointer_width() + 8) & ~uint64_t(1);
}

void pend(KernelContext &context, ApiCall &call, uint64_t overlapped)
{
	call.store_pointer(overlapped, status_pending);
	call.store_pointer(overlapped + call.pointer_width(), 0);
	if (const auto event = event_of(call, overlapped))
		context.objects.set_event(event, false);
	call.ret(error_io_pending);
}

// Ends an operation that is over inside its call. One that failed completes nothing but the call.
void done(KernelContext &context, ApiCall &call, Queue &queue, uint64_t overlapped, uint64_t counted, Outcome outcome)
{
	if (counted)
		call.store<uint32_t>(counted, uint32_t(outcome.bytes));
	if (overlapped && !outcome.error)
		complete_file_io(context, queue, overlapped, call.pointer_width(), 0, outcome.bytes);
	call.ret(outcome.error);
}

std::shared_ptr<Queue> queue_of(KernelContext &context, uint64_t handle)
{
	return context.objects.object_as<Queue>(handle);
}

std::shared_ptr<Request> request_of(const Queue &queue, uint64_t id)
{
	const auto found = queue.given.find(id);
	return found == queue.given.end() ? nullptr : found->second;
}

void receive_request(Server &server, ApiCall &call)
{
	auto &context = server.context;
	ArgumentCursor given(call);
	const auto queue = queue_of(context, given.word());
	Waiting into;
	into.request = given.wide();
	into.flags = given.number();
	into.buffer = given.word();
	into.size = given.number();
	const auto counted = given.word();
	into.overlapped = given.word();
	into.width = given.width;
	into.queue = queue;
	if (!queue || !into.buffer || (!counted && !into.overlapped))
		return call.ret(queue ? error_invalid_parameter : error_invalid_handle);
	if (into.size < request_size(given.width, queue->second))
		return call.ret(error_insufficient_buffer);
	if (queue->stopped)
		return call.ret(error_operation_aborted);
	auto outcome = server.receive(*queue, into);
	if (!outcome && into.overlapped) {
		queue->readers.push_back(into);
		return pend(context, call, into.overlapped);
	}
	if (!outcome) {
		HostWait waiting;
		context.threads.block([&] { return queue->stopped || !queue->arrived.empty(); }, std::nullopt);
		outcome = queue->stopped ? Outcome{error_operation_aborted, 0} : server.receive(*queue, into).value_or(Outcome{error_operation_aborted, 0});
	}
	done(context, call, *queue, into.overlapped, counted, *outcome);
}

void receive_body(Server &server, ApiCall &call)
{
	auto &context = server.context;
	ArgumentCursor given(call);
	const auto queue = queue_of(context, given.word());
	const auto request = queue ? request_of(*queue, given.wide()) : nullptr;
	if (!queue || !request)
		return call.ret(queue ? error_connection_invalid : error_invalid_handle);
	Waiting into;
	into.flags = given.number();
	into.buffer = given.word();
	into.size = given.number();
	const auto counted = given.word();
	into.overlapped = given.word();
	into.width = given.width;
	into.queue = queue;
	if (!into.buffer || !into.size)
		return call.ret(error_invalid_parameter);
	auto outcome = request->readers.empty() ? server.read_body(*request, into) : std::nullopt;
	if (!outcome && into.overlapped) {
		request->readers.push_back(into);
		return pend(context, call, into.overlapped);
	}
	// The condition of a wait is looked at as often as the scheduler likes, so it takes nothing of the body.
	while (!outcome) {
		HostWait waiting;
		context.threads.block([&] { return !request->body.empty() || request->complete || request->connection->broken; }, std::nullopt);
		outcome = server.read_body(*request, into);
	}
	server.resume(request->connection);
	done(context, call, *queue, into.overlapped, counted, *outcome);
}

void answer(Server &server, ApiCall &call, bool with_head)
{
	auto &context = server.context;
	ArgumentCursor given(call);
	const auto queue = queue_of(context, given.word());
	const auto id = given.wide();
	const auto flags = given.number();
	const auto count = with_head ? 0 : uint16_t(given.word());
	const auto from = given.word();
	if (with_head)
		given.word();
	const auto counted = given.word();
	given.word();
	given.word();
	const auto overlapped = given.word();
	const auto request = queue ? request_of(*queue, id) : nullptr;
	if (!queue || !request)
		return call.ret(queue ? error_connection_invalid : error_invalid_handle);
	if (request->answered == with_head || (with_head && !from))
		return call.ret(error_invalid_parameter);
	Answer built(call, server, *request);
	if (const auto error = with_head ? built.head(from, flags, queue->second) : built.chunks(count, from))
		return call.ret(error);
	// The answer to a request for the head alone has no body.
	if (request->verb != "HEAD" || request->raw)
		built.bytes.insert(built.bytes.end(), built.body.begin(), built.body.end());
	const bool last = !(flags & send_more);
	const auto connection = request->connection;
	request->answered = true;
	const auto error = server.send(*request, built.bytes, last, flags & send_disconnects);
	if (last || error)
		queue->given.erase(id);
	const auto size = uint32_t(built.bytes.size());
	if (!error && !connection->broken && connection->output.size() > (size_t(1) << 20)) {
		// So much waits for the peer that the program waits as well.
		if (overlapped) {
			Waiting waiting;
			waiting.queue = queue;
			waiting.overlapped = overlapped;
			waiting.width = given.width;
			waiting.size = size;
			connection->draining.push_back(waiting);
			return pend(context, call, overlapped);
		}
		HostWait waiting;
		context.threads.block([&] { return connection->broken || connection->output.empty(); }, std::nullopt);
	}
	done(context, call, *queue, overlapped, counted, {error, error ? 0 : size});
}

void wait_disconnect(Server &server, ApiCall &call, bool extended)
{
	ArgumentCursor given(call);
	const auto queue = queue_of(server.context, given.word());
	const auto connection = server.connection(given.wide());
	if (extended)
		given.word();
	const auto overlapped = given.word();
	if (!queue || !connection)
		return call.ret(queue ? error_connection_invalid : error_invalid_handle);
	if (overlapped) {
		Waiting waiting;
		waiting.queue = queue;
		waiting.overlapped = overlapped;
		waiting.width = given.width;
		connection->leaving.push_back(waiting);
		return pend(server.context, call, overlapped);
	}
	HostWait waiting;
	server.context.threads.block([&] { return connection->broken; }, std::nullopt);
	call.ret(0);
}

// ---- the settings of the service ----

constexpr std::u16string_view settings_path = u"SYSTEM\\CurrentControlSet\\Services\\HTTP\\Parameters\\";

struct Setting {
	std::u16string key, name;
	std::vector<uint8_t> value;
};

// A setting a program gives: the rights to an address with their text, or an address of the computer to listen at. Certificates are kept as
// the program gives them, by the port they are for.
std::optional<Setting> setting_of(ApiCall &call, uint32_t kind, uint64_t from)
{
	const size_t width = call.pointer_width();
	const auto bytes_of = [](std::u16string_view text) {
		const auto *const start = reinterpret_cast<const uint8_t *>(text.data());
		return std::vector<uint8_t>(start, start + text.size() * 2);
	};
	const auto address_text = [&](uint64_t address) {
		static constexpr char digits[] = "0123456789ABCDEF";
		std::u16string text;
		if (address)
			for (const auto byte : call.read(address, call.load<uint16_t>(address) == 23 ? 28 : 16)) {
				text += char16_t(digits[byte >> 4]);
				text += char16_t(digits[byte & 15]);
			}
		return text;
	};
	if (kind == 0)
		return Setting{u"ListenOnlyList", address_text(call.load_pointer(from + width)), {}};
	if (kind == 1) {
		const auto size = call.load<uint32_t>(from + width);
		const auto hash = call.load_pointer(from + 2 * width);
		return Setting{u"SslBindingInfo", address_text(call.load_pointer(from)), size && size <= 64 && hash ? call.read(hash, size) : std::vector<uint8_t>()};
	}
	if (kind != 2)
		return std::nullopt;
	const auto url = call.load_pointer(from), rights = call.load_pointer(from + width);
	const auto text = rights ? call.wide(rights) : std::u16string();
	return Setting{u"UrlAclInfo", url ? call.wide(url) : std::u16string(), bytes_of(text + u'\0')};
}

void change_setting(NativeRegistry &registry, ApiCall &call, bool remove)
{
	constexpr uint32_t text_type = 1, binary_type = 3;
	const auto kind = call.u32(1);
	const auto setting = call[2] ? setting_of(call, kind, call[2]) : std::nullopt;
	if (!setting || setting->name.empty() || (kind == 2 && !Prefix::parse(setting->name)))
		return call.ret(error_invalid_parameter);
	uint64_t key = 0;
	uint32_t disposition = 0, type = 0;
	std::vector<uint8_t> data;
	if (const auto error = registry.create(machine_root, std::u16string(settings_path) + setting->key, key, disposition))
		return call.ret(error);
	const bool there = !registry.query(key, setting->name, type, data);
	uint32_t error = there ? error_already_exists : 0;
	if (remove)
		error = there ? registry.remove_value(key, setting->name) : error_file_not_found;
	else if (!there)
		error = registry.set(key, setting->name, kind == 2 ? text_type : binary_type, setting->value);
	registry.close(key);
	call.ret(error);
}

// The rights to one address, or the next in the list of them all.
void query_setting(NativeRegistry &registry, ApiCall &call)
{
	constexpr uint32_t no_more_items = 259;
	const size_t width = call.pointer_width();
	const auto input = call[2], output = call[4], counted = call[6];
	if (call.u32(1) != 2)
		return call.ret(call.u32(1) < 2 ? error_file_not_found : error_invalid_parameter);
	if (!input || !counted)
		return call.ret(error_invalid_parameter);
	const auto how = call.load<uint32_t>(input);
	const auto wanted = call.load_pointer(input + width);
	const auto index = call.load<uint32_t>(input + 2 * width);
	uint64_t key = 0;
	uint32_t type = 0;
	std::u16string name;
	std::vector<uint8_t> data;
	auto error = registry.open(machine_root, std::u16string(settings_path) + u"UrlAclInfo", key);
	if (!error && how == 0) {
		name = wanted ? call.wide(wanted) : std::u16string();
		error = registry.query(key, name, type, data);
	} else if (!error) {
		error = registry.enum_value(key, index, name, type, data);
	}
	if (key)
		registry.close(key);
	if (error)
		return call.ret(how == 0 ? error_file_not_found : no_more_items);
	Block block(output, width, 2 * width);
	std::u16string rights(data.size() / 2, u'\0');
	std::memcpy(rights.data(), data.data(), rights.size() * 2);
	block.pointer(block.text(name));
	block.pointer(block.text(std::u16string_view(rights.c_str())));
	call.store<uint32_t>(counted, uint32_t(block.bytes.size()));
	if (call.u32(5) < block.bytes.size() || !output)
		return call.ret(error_insufficient_buffer);
	call.write(output, block.bytes);
	call.ret(0);
}

}

void register_httpapi(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	const auto server = std::make_shared<Server>(context);
	const auto version_fits = [](uint32_t version) { return version == 1 || version == 2; };
	const auto make_queue = [server, &context](ApiCall &call, uint64_t handle_at, bool second) {
		const auto made = context.objects.add_object(std::make_shared<Queue>(*server, second));
		if (!made.status)
			call.store_pointer(handle_at, made.value);
		call.ret(made.status ? 8 : 0);
	};
	registry.add("HttpInitialize", 3, [version_fits](ApiCall &call) {
		constexpr uint32_t server_or_settings = 3;
		if (!version_fits(call.u32(0)))
			return call.ret(error_revision_mismatch);
		call.ret(call[2] || !call.u32(1) || (call.u32(1) & ~server_or_settings) ? error_invalid_parameter : 0);
	});
	registry.add("HttpTerminate", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("HttpCreateHttpHandle", 2, [make_queue](ApiCall &call) {
		if (!call[0] || call.u32(1))
			return call.ret(error_invalid_parameter);
		make_queue(call, call[0], false);
	});
	registry.add("HttpCreateRequestQueue", 5, [make_queue, version_fits](ApiCall &call) {
		constexpr uint32_t opens = 1;
		if (!version_fits(call.u32(0)))
			return call.ret(error_revision_mismatch);
		// The queues of other processes are theirs alone.
		if (!call[4] || (call.u32(3) & opens))
			return call.ret(call[4] ? error_file_not_found : error_invalid_parameter);
		make_queue(call, call[4], true);
	});
	const auto stop = [server, &context](ApiCall &call, bool close) {
		const auto queue = queue_of(context, call[0]);
		if (!queue)
			return call.ret(error_invalid_handle);
		server->stop(*queue);
		if (close)
			context.objects.close(call[0]);
		call.ret(0);
	};
	registry.add("HttpCloseRequestQueue", 1, [stop](ApiCall &call) { stop(call, true); });
	registry.add("HttpShutdownRequestQueue", 1, [stop](ApiCall &call) { stop(call, false); });

	registry.add("HttpCreateServerSession", 3, [server, version_fits](ApiCall &call) {
		if (!version_fits(call.u32(0)) || !call[1])
			return call.ret(call[1] ? error_revision_mismatch : error_invalid_parameter);
		server->sessions[++server->last_id] = true;
		call.store<uint64_t>(call[1], server->last_id);
		call.ret(0);
	});
	registry.add("HttpCloseServerSession", 2, [server](ApiCall &call) {
		const auto session = ArgumentCursor(call).wide();
		if (!server->sessions.erase(session))
			return call.ret(error_invalid_parameter);
		std::vector<uint64_t> groups;
		for (const auto &[id, group] : server->groups)
			if (group.session == session)
				groups.push_back(id);
		for (const auto id : groups)
			server->remove_group(id);
		call.ret(0);
	});
	registry.add("HttpCreateUrlGroup", 4, [server](ApiCall &call) {
		ArgumentCursor given(call);
		const auto session = given.wide(), group_at = given.word();
		if (!server->sessions.contains(session) || !group_at)
			return call.ret(error_invalid_parameter);
		server->groups[++server->last_id].session = session;
		call.store<uint64_t>(group_at, server->last_id);
		call.ret(0);
	});
	registry.add("HttpCloseUrlGroup", 2, [server](ApiCall &call) {
		const auto group = ArgumentCursor(call).wide();
		if (!server->groups.contains(group))
			return call.ret(error_invalid_parameter);
		server->remove_group(group);
		call.ret(0);
	});
	registry.add("HttpAddUrlToUrlGroup", 6, [server](ApiCall &call) {
		ArgumentCursor given(call);
		Server::Address address;
		address.group = given.wide();
		const auto url = given.word();
		address.url_context = given.wide();
		const auto prefix = url ? Prefix::parse(call.wide(url)) : std::nullopt;
		if (!server->groups.contains(address.group) || !prefix)
			return call.ret(error_invalid_parameter);
		address.prefix = *prefix;
		call.ret(server->add(std::move(address)));
	});
	registry.add("HttpRemoveUrlFromUrlGroup", 4, [server](ApiCall &call) {
		constexpr uint32_t all = 1;
		ArgumentCursor given(call);
		const auto group = given.wide(), url = given.word();
		const auto found = server->groups.find(group);
		if (found == server->groups.end())
			return call.ret(error_invalid_parameter);
		if (given.number() & all) {
			const auto kept = found->second;
			server->remove_group(group);
			server->groups[group] = kept;
			return call.ret(0);
		}
		const auto prefix = url ? Prefix::parse(call.wide(url)) : std::nullopt;
		call.ret(prefix ? server->remove(*prefix, group, nullptr) : error_invalid_parameter);
	});
	registry.add("HttpAddUrl", 3, [server, &context](ApiCall &call) {
		const auto queue = queue_of(context, call[0]);
		const auto prefix = call[1] ? Prefix::parse(call.wide(call[1])) : std::nullopt;
		if (!queue || !prefix)
			return call.ret(queue ? error_invalid_parameter : error_invalid_handle);
		call.ret(server->add({*prefix, 0, 0, queue}));
	});
	registry.add("HttpRemoveUrl", 2, [server, &context](ApiCall &call) {
		const auto queue = queue_of(context, call[0]);
		const auto prefix = call[1] ? Prefix::parse(call.wide(call[1])) : std::nullopt;
		if (!queue || !prefix)
			return call.ret(queue ? error_invalid_parameter : error_invalid_handle);
		call.ret(server->remove(*prefix, 0, queue.get()));
	});

	// Of the properties, the queue of a group and whether it is active have a part in what goes where; the others are limits, logs and
	// quality of service, which are taken as they are.
	constexpr uint32_t state_property = 5, binding_property = 7, properties = 13;
	registry.add("HttpSetUrlGroupProperty", 5, [server, &context](ApiCall &call) {
		ArgumentCursor given(call);
		const auto group = server->groups.find(given.wide());
		const auto property = given.number();
		const auto from = given.word();
		const auto size = given.number();
		if (group == server->groups.end() || property >= properties || !from)
			return call.ret(error_invalid_parameter);
		const bool present = size >= 4 && (call.load<uint32_t>(from) & 1);
		if (property == binding_property) {
			if (size < 2 * given.width)
				return call.ret(error_invalid_parameter);
			const auto queue = present ? queue_of(context, call.load_pointer(from + given.width)) : nullptr;
			if (present && !queue)
				return call.ret(error_invalid_parameter);
			group->second.queue = queue;
		} else if (property == state_property && size >= 8) {
			group->second.active = !present || !call.load<uint32_t>(from + 4);
		}
		call.ret(0);
	});
	registry.add("HttpQueryUrlGroupProperty", 6, [server](ApiCall &call) {
		ArgumentCursor given(call);
		const auto group = server->groups.find(given.wide());
		const auto property = given.number();
		const auto into = given.word();
		const auto room = given.number();
		const auto needed = given.word();
		if (group == server->groups.end() || property != state_property)
			return call.ret(error_invalid_parameter);
		if (needed)
			call.store<uint32_t>(needed, 8);
		if (!into || room < 8)
			return call.ret(error_more_data);
		call.store<uint32_t>(into, 1);
		call.store<uint32_t>(into + 4, group->second.active ? 0 : 1);
		call.ret(0);
	});
	registry.add("HttpSetServerSessionProperty", 5, [server](ApiCall &call) {
		ArgumentCursor given(call);
		const auto session = given.wide();
		call.ret(server->sessions.contains(session) && given.number() < properties ? 0 : error_invalid_parameter);
	});
	registry.add("HttpQueryServerSessionProperty", 6, [](ApiCall &call) { call.ret(error_not_supported); });
	registry.add("HttpSetRequestQueueProperty", 6, [&context](ApiCall &call) {
		call.ret(!queue_of(context, call[0]) ? error_invalid_handle : call.u32(1) < properties ? 0 : error_invalid_parameter);
	});
	registry.add("HttpQueryRequestQueueProperty", 7, [&context](ApiCall &call) {
		constexpr uint32_t length_property = 4, default_length = 1000;
		if (!queue_of(context, call[0]))
			return call.ret(error_invalid_handle);
		if (call.u32(1) != length_property)
			return call.ret(error_not_supported);
		if (call[5])
			call.store<uint32_t>(call[5], 4);
		if (!call[2] || call.u32(3) < 4)
			return call.ret(error_more_data);
		call.store<uint32_t>(call[2], default_length);
		call.ret(0);
	});

	registry.add("HttpReceiveHttpRequest", 8, [server](ApiCall &call) { receive_request(*server, call); });
	registry.add("HttpReceiveRequestEntityBody", 8, [server](ApiCall &call) { receive_body(*server, call); });
	registry.add("HttpSendHttpResponse", 11, [server](ApiCall &call) { answer(*server, call, true); });
	registry.add("HttpSendResponseEntityBody", 11, [server](ApiCall &call) { answer(*server, call, false); });
	registry.add("HttpWaitForDisconnect", 4, [server](ApiCall &call) { wait_disconnect(*server, call, false); });
	registry.add("HttpWaitForDisconnectEx", 5, [server](ApiCall &call) { wait_disconnect(*server, call, true); });
	registry.add("HttpCancelHttpRequest", 4, [server, &context](ApiCall &call) {
		ArgumentCursor given(call);
		const auto queue = queue_of(context, given.word());
		const auto id = given.wide(), overlapped = given.word();
		const auto request = queue ? request_of(*queue, id) : nullptr;
		if (!request)
			return call.ret(queue ? error_connection_invalid : error_invalid_handle);
		server->drop(request->connection);
		queue->given.erase(id);
		done(context, call, *queue, overlapped, 0, {});
	});
	registry.add("HttpWaitForDemandStart", 2, [](ApiCall &call) { call.ret(error_not_supported); });
	registry.add("HttpReceiveClientCertificate", 8, [](ApiCall &call) { call.ret(error_not_found); });

	registry.add("HttpFlushResponseCache", 4, [server, &context](ApiCall &call) {
		constexpr uint32_t with_below = 1;
		const auto queue = queue_of(context, call[0]);
		const auto name = call[1] ? call.wide(call[1]) : std::u16string();
		if (!queue || name.empty())
			return call.ret(queue ? error_invalid_parameter : error_invalid_handle);
		std::erase_if(server->fragments, [&](const auto &one) { return one.first == name || ((call.u32(2) & with_below) && one.first.starts_with(name)); });
		done(context, call, *queue, call[3], 0, {});
	});
	registry.add("HttpAddFragmentToCache", 5, [server, &context](ApiCall &call) {
		const auto queue = queue_of(context, call[0]);
		if (!queue || !call[1] || !call[2] || !call[3])
			return call.ret(queue ? error_invalid_parameter : error_invalid_handle);
		Request none;
		Answer built(call, *server, none);
		if (const auto error = built.chunks(1, call[2]))
			return call.ret(error);
		server->fragments[call.wide(call[1])] = std::move(built.body);
		done(context, call, *queue, call[4], 0, {});
	});
	registry.add("HttpReadFragmentFromCache", 7, [server, &context](ApiCall &call) {
		const auto queue = queue_of(context, call[0]);
		if (!queue || !call[1])
			return call.ret(queue ? error_invalid_parameter : error_invalid_handle);
		const auto found = server->fragments.find(call.wide(call[1]));
		if (found == server->fragments.end())
			return call.ret(error_file_not_found);
		const auto &bytes = found->second;
		const uint64_t start = call[2] ? call.load<uint64_t>(call[2]) : 0, wanted = call[2] ? call.load<uint64_t>(call[2] + 8) : UINT64_MAX;
		const auto size = start > bytes.size() ? 0 : std::min<uint64_t>(wanted, bytes.size() - start);
		if (call.u32(4) < size) {
			if (call[5])
				call.store<uint32_t>(call[5], uint32_t(size));
			return call.ret(error_insufficient_buffer);
		}
		if (size)
			call.write(call[3], std::span<const uint8_t>(bytes.data() + start, size_t(size)));
		done(context, call, *queue, call[6], call[5], {0, size});
	});
	registry.add("HttpSetServiceConfiguration", 5, [&hive](ApiCall &call) { change_setting(hive, call, false); });
	registry.add("HttpDeleteServiceConfiguration", 5, [&hive](ApiCall &call) { change_setting(hive, call, true); });
	registry.add("HttpQueryServiceConfiguration", 8, [&hive](ApiCall &call) { query_setting(hive, call); });
}

}
