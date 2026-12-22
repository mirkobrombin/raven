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

uint32_t windows_error(int error)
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
