#pragma once

#include "hid_report.h"
#include "kernel_context.h"
#include "file_objects.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Game controllers that speak the HID protocol, opened by the name of their interface: reports are read from and written to the host's
// device, and hid.dll asks for the rest through control codes.

namespace raven {

struct HidPort {
	HidLayout layout;
	std::vector<uint8_t> preparsed;
	std::u16string name, serial;
	uint16_t vendor = 0, product = 0;
	// The reads that wait for a report.
	struct Waiting {
		uint64_t overlapped;
		bool cancelled = false;
	};
	std::mutex lock;
	std::vector<std::shared_ptr<Waiting>> waiting;
	// Ends the reads of an OVERLAPPED, or all of them; false when there was none.
	bool cancel(uint64_t overlapped);
};

// Opens the interface a path names; false when it is no HID path. The call has its answer otherwise.
bool open_hid_device(KernelContext &context, ApiCall &call, const std::u16string &path, uint32_t access, uint32_t flags, bool inherit);
// ReadFile, WriteFile and DeviceIoControl on an open one.
void read_hid_report(KernelContext &context, ApiCall &call, const std::shared_ptr<FileObject> &file);
void write_hid_report(KernelContext &context, ApiCall &call, const std::shared_ptr<FileObject> &file);
void control_hid_device(KernelContext &context, ApiCall &call, const std::shared_ptr<FileObject> &file);

}
