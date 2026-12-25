#include "hid_device.h"

#include "child_process.h"
#include "completion_port.h"
#include "device_tree.h"
#include "pipe.h"
#include "text.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <linux/hidraw.h>
#include <optional>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint64_t invalid_handle = UINT64_MAX;
constexpr uint32_t overlapped_flag = 0x40000000U;

// The codes of the HID class driver: a device type, a number and how the buffers are passed.
constexpr uint32_t hid_code(uint32_t number, uint32_t method) { return 0xb0000U | number << 2 | method; }
constexpr uint32_t set_feature = hid_code(100, 1), set_output = hid_code(101, 1), get_feature = hid_code(100, 2), get_input = hid_code(104, 2);
constexpr uint32_t get_descriptor = hid_code(100, 3), flush_queue = hid_code(101, 3), get_information = hid_code(106, 0);
constexpr uint32_t get_buffers = hid_code(104, 0), set_buffers = hid_code(105, 0);
constexpr uint32_t get_maker = hid_code(110, 2), get_product = hid_code(111, 2), get_serial = hid_code(112, 2);

uint32_t transfer_error(int error)
{
	return error == ENODEV || error == EIO ? 1167 : error == EACCES || error == EPERM ? 5 : error == ENOENT ? 2 : error == EINVAL ? 87 : 31;
}

// A report that has come, as Windows gives it: its number first, 0 when the device numbers none, and as long as the longest. Empty when
// none has; nothing when the device is gone.
std::optional<std::vector<uint8_t>> take_report(int descriptor, const HidLayout &layout)
{
	std::vector<uint8_t> report(std::max<size_t>(layout.length[0], 1) + 4096);
	const size_t number = layout.numbered ? 0 : 1;
	ssize_t count;
	do
		count = ::read(descriptor, report.data() + number, report.size() - number);
	while (count < 0 && errno == EINTR);
	if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
		return std::nullopt;
	report.resize(count > 0 ? layout.length[0] : 0);
	return report;
}

void answer(KernelContext &context, ApiCall &call, FileObject &file, uint64_t count_at, uint64_t overlapped, uint32_t error, uint64_t count)
{
	if (count_at)
		call.store<uint32_t>(count_at, uint32_t(count));
	if (error) {
		call.fail(error);
		return;
	}
	const size_t width = call.pointer_width();
	if (overlapped && file.flags & overlapped_flag) {
		complete_file_io(context, file, overlapped, width, 0, count);
	} else if (overlapped) {
		call.store_pointer(overlapped, 0);
		call.store_pointer(overlapped + width, count);
	}
	call.ret(1);
}

std::vector<uint8_t> text_bytes(const std::u16string &text)
{
	std::vector<uint8_t> bytes((text.size() + 1) * 2);
	std::memcpy(bytes.data(), text.data(), text.size() * 2);
	return bytes;
}

}

bool HidPort::cancel(uint64_t overlapped)
{
	const std::lock_guard hold(lock);
	bool found = false;
	for (const auto &read : waiting)
		if (!overlapped || read->overlapped == overlapped)
			read->cancelled = found = true;
	return found;
}

bool open_hid_device(KernelContext &context, ApiCall &call, const std::u16string &path, uint32_t access, uint32_t flags, bool inherit)
{
	constexpr std::u16string_view start = u"\\\\?\\hid#", other = u"\\\\.\\hid#";
	if (path.size() < start.size() || (!equal_fold(std::u16string_view(path).substr(0, start.size()), start) && !equal_fold(std::u16string_view(path).substr(0, other.size()), other)))
		return false;
	const auto tree = read_device_tree();
	const auto found = std::find_if(tree.begin(), tree.end(), [&](const auto &device) {
		return !device.node.empty() && std::any_of(device.interfaces.begin(), device.interfaces.end(), [&](const auto &item) {
			return item.guid == hid_interface && equal_fold(std::u16string_view(item.path).substr(4), std::u16string_view(path).substr(4));
		});
	});
	if (found == tree.end()) {
		call.fail(2, invalid_handle);
		return true;
	}
	// A program that only asks what the device is opens it without any access, which the host has no word for.
	const bool reads = access & 0x90000001U, writes = access & 0x50000002U;
	const int descriptor = ::open(found->node.c_str(), (writes ? O_RDWR : O_RDONLY) | O_NONBLOCK | O_CLOEXEC);
	if (descriptor < 0 && (reads || writes)) {
		call.fail(transfer_error(errno), invalid_handle);
		return true;
	}
	auto port = std::make_shared<HidPort>();
	std::ifstream report("/sys/class/hidraw/" + found->node.filename().string() + "/device/report_descriptor", std::ios::binary);
	const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(report), {}};
	if (auto layout = parse_hid_report(bytes))
		port->layout = std::move(*layout);
	port->preparsed = port->layout.preparsed();
	port->name = found->name;
	port->serial = found->serial;
	port->vendor = found->vendor;
	port->product = found->product;
	auto file = std::make_shared<FileObject>(descriptor, access, false, found->node, path, flags);
	file->hid = std::move(port);
	const auto made = context.objects.add_object(file);
	if (!made.status && inherit)
		context.objects.set_inherit(made.value, true);
	call.ret(made.status ? invalid_handle : made.value);
	call.set_last_error(made.status ? 8 : 0);
	return true;
}

void read_hid_report(KernelContext &context, ApiCall &call, const std::shared_ptr<FileObject> &file)
{
	const auto port = file->hid;
	const uint64_t buffer = call[1], count_at = call[3], overlapped = call[4];
	const uint32_t length = port->layout.length[0];
	if (count_at)
		call.store<uint32_t>(count_at, 0);
	if ((!count_at && !overlapped) || call.u32(2) < length || !length) {
		call.fail(!count_at && !overlapped ? 87 : length ? 1784 : 1);
		return;
	}
	auto report = take_report(file->descriptor, port->layout);
	const bool asynchronous = overlapped && file->flags & overlapped_flag;
	if (report && report->empty() && !asynchronous) {
		HostWait waiting;
		context.threads.block([&] {
			report = take_report(file->descriptor, port->layout);
			return !report || !report->empty();
		}, std::nullopt, false, true);
	}
	if (!report || !report->empty() || !asynchronous) {
		if (report)
			call.write(buffer, *report);
		answer(context, call, *file, count_at, overlapped, report ? 0 : 1167, report ? report->size() : 0);
		return;
	}
	const size_t width = call.pointer_width();
	call.store_pointer(overlapped, 0x103);
	call.store_pointer(overlapped + width, 0);
	auto read = std::make_shared<HidPort::Waiting>(HidPort::Waiting{overlapped});
	{
		const std::lock_guard hold(port->lock);
		port->waiting.push_back(read);
	}
	const std::weak_ptr<FileObject> handle = file;
	context.reactor->add([&context, handle, port, read, buffer, overlapped, width, completion = file->port, key = file->key]() {
		const auto file = handle.lock();
		std::optional<std::vector<uint8_t>> report;
		if (file && !read->cancelled) {
			report = take_report(file->descriptor, port->layout);
			if (report && report->empty())
				return false;
		}
		{
			const std::lock_guard hold(port->lock);
			std::erase(port->waiting, read);
		}
		if (report)
			context.process.write_memory(buffer, *report);
		// A closed handle and a cancelled read end alike; a device that was pulled out says so.
		finish_pending_io(context, completion, key, overlapped, width, report ? 0 : !file || read->cancelled ? 995 : 1167, report ? report->size() : 0);
		return true;
	}, file->descriptor, short(POLLIN));
	call.fail(997);
}

void write_hid_report(KernelContext &context, ApiCall &call, const std::shared_ptr<FileObject> &file)
{
	const uint32_t size = call.u32(2), length = file->hid->layout.length[1];
	if (!length || !size || size > length) {
		answer(context, call, *file, call[3], call[4], length ? 87 : 1, 0);
		return;
	}
	// The host takes the number of the report first too, 0 when there is none, and reports of any length up to the longest.
	const auto bytes = call.read(call[1], size);
	ssize_t sent;
	do
		sent = ::write(file->descriptor, bytes.data(), bytes.size());
	while (sent < 0 && errno == EINTR);
	answer(context, call, *file, call[3], call[4], sent < 0 ? transfer_error(errno) : 0, sent < 0 ? 0 : size);
}

void control_hid_device(KernelContext &context, ApiCall &call, const std::shared_ptr<FileObject> &file)
{
	const auto &port = *file->hid;
	const uint32_t code = call.u32(1), in_size = call.u32(3), out_size = call.u32(5);
	const uint64_t in = call[2], out = call[4];
	const auto finish = [&](uint32_t error, uint64_t count) { answer(context, call, *file, call[6], call[7], error, count); };
	const auto give = [&](const std::vector<uint8_t> &bytes) {
		if (!out || out_size < bytes.size()) {
			finish(out ? 122 : 87, 0);
			return;
		}
		call.write(out, bytes);
		finish(0, bytes.size());
	};
	switch (code) {
	case get_descriptor: give(port.preparsed); return;
	case get_information: {
		// HID_COLLECTION_INFORMATION: the size of the preparsed data, that it is not polled, and the device's numbers.
		std::vector<uint8_t> bytes(12);
		const auto size = uint32_t(port.preparsed.size());
		const uint16_t numbers[] = {port.vendor, port.product, 0x0100};
		std::memcpy(bytes.data(), &size, 4);
		std::memcpy(bytes.data() + 6, numbers, 6);
		give(bytes);
		return;
	}
	case get_maker: finish(1168, 0); return;
	case get_product: give(text_bytes(port.name)); return;
	case get_serial: port.serial.empty() ? finish(1168, 0) : give(text_bytes(port.serial)); return;
	case get_buffers: give({64, 0, 0, 0}); return;
	case set_buffers: finish(0, 0); return;
	case flush_queue:
		while (const auto report = take_report(file->descriptor, port.layout))
			if (report->empty())
				break;
		finish(0, 0);
		return;
	case set_feature:
	case set_output: {
		if (!in || !in_size || in_size > 4096) {
			finish(87, 0);
			return;
		}
		auto bytes = call.read(in, in_size);
		const auto sent = code == set_feature ? ::ioctl(file->descriptor, HIDIOCSFEATURE(bytes.size()), bytes.data()) : int(::write(file->descriptor, bytes.data(), bytes.size()));
		finish(sent < 0 ? transfer_error(errno) : 0, sent < 0 ? 0 : in_size);
		return;
	}
	case get_feature:
	case get_input: {
		if (!out || !out_size || out_size > 4096) {
			finish(87, 0);
			return;
		}
		// The first byte says which report is asked for, and stays in front of what comes.
		std::vector<uint8_t> bytes(out_size);
		bytes[0] = call.load<uint8_t>(in && in_size ? in : out);
#ifdef HIDIOCGINPUT
		const int got = ::ioctl(file->descriptor, code == get_feature ? HIDIOCGFEATURE(bytes.size()) : HIDIOCGINPUT(bytes.size()), bytes.data());
#else
		const int got = code == get_feature ? ::ioctl(file->descriptor, HIDIOCGFEATURE(bytes.size()), bytes.data()) : -1;
#endif
		if (got < 0) {
			finish(transfer_error(errno), 0);
			return;
		}
		bytes.resize(size_t(got));
		give(bytes);
		return;
	}
	default: finish(1, 0); return;
	}
}

}
