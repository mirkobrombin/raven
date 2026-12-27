#pragma once

#include "guest_listings.h"
#include "objects.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <unistd.h>
#include <vector>

namespace raven {

class CompletionPort;
class FindObject;
class DirectoryWatch;
struct HidPort;

// An open file or directory; the host descriptor carries the Windows file pointer.
// A COM port opened on a Linux serial device: what the comm functions set that termios does not keep.
struct SerialPort {
	std::mutex lock;
	// ReadIntervalTimeout, ReadTotalTimeoutMultiplier, ReadTotalTimeoutConstant, WriteTotalTimeoutMultiplier, WriteTotalTimeoutConstant.
	uint32_t timeouts[5] = {};
	uint32_t mask = 0;
	// The DCB as the program last set it, given back by GetCommState.
	std::vector<uint8_t> dcb;
};

// A stretch of a file mapped for large reads, which the kernel copies from there straight into the guest: moved when a read leaves it.
class FileWindow {
public:
	FileWindow() = default;
	~FileWindow();
	FileWindow(const FileWindow &) = delete;
	FileWindow &operator=(const FileWindow &) = delete;
	// The bytes of the file at `position`, `size` of them, all inside the file; null where the file cannot be mapped. Another program
	// may still cut the file short, so only system calls read them, which fail where the processor would stop the runtime.
	const uint8_t *at(int descriptor, uint64_t position, size_t size);

private:
	static constexpr uint64_t length = 32 << 20, step = 1 << 20;
	uint8_t *base = nullptr;
	uint64_t start = 0;
};

class FileObject : public KernelObject {
public:
	std::u16string_view type_name() const override { return u"File"; }
	uint32_t default_access() const override { return access; }
	FileObject(int descriptor, uint32_t access, bool directory, std::filesystem::path path, std::u16string dos_path, uint32_t flags)
		: descriptor(descriptor), access(access), directory(directory), path(std::move(path)), dos_path(std::move(dos_path)), flags(flags) {}
	~FileObject() override;
	// Synchronous file handles are always signaled.
	int signaled(uint32_t) const override { return 1; }
	int descriptor;
	// A writable description of the same file for the byte-range locks of a handle opened only for reading, opened on first use.
	int lock_descriptor = -1;
	// A readable description that holds the sharing marks of a file opened only for writing.
	int share_descriptor = -1;
	uint32_t access;
	bool directory;
	// Opened on a link itself (FILE_FLAG_OPEN_REPARSE_POINT): deleting it removes the link, whatever it points to.
	bool link = false;
	std::filesystem::path path;
	std::u16string dos_path;
	uint32_t flags;
	std::mutex directory_mutex;
	// Held while the file pointer is read or moved, which calls served beside the turn and in it both do (see read_beside).
	std::mutex transfer;
	FileWindow window;
	// The guest's own descriptor of the open file, which it moves long pieces through itself (see long_transfer), and what closes it.
	int guest_descriptor = -1;
	std::function<void(int)> drop_guest_descriptor;
	std::shared_ptr<FindObject> directory_scan;
	std::u16string directory_pattern;
	bool describe(InheritedHandle &record) const override
	{
		if (descriptor < 0)
			return false;
		record.kind = "file";
		record.descriptor = descriptor;
		record.access = access;
		record.flags = flags;
		record.bits = directory ? 1 : 0;
		record.text = dos_path;
		record.path = path.string();
		return true;
	}
	// Ends the operations on the object that wait, or the one of an OVERLAPPED; whether there were any.
	virtual bool cancel(uint64_t) { return false; }
	bool readable() const { return access & (0x80000000U | 0x10000000U | 0x1U); }
	// The completion port the handle is associated with, and the key its packets carry. FILE_SKIP_COMPLETION_PORT_ON_SUCCESS: a
	// transfer that finishes inside the call does not also queue a completion; the event one does not set the event either.
	std::shared_ptr<CompletionPort> port;
	uint64_t key = 0;
	bool skip_port_on_success = false, skip_event_on_success = false;
	// The changes ReadDirectoryChangesW reports on a directory handle, from its first call on.
	std::shared_ptr<DirectoryWatch> directory_watch;
	// Set for a COM port opened on a serial device (a sandbox.conf "serial" line).
	std::shared_ptr<SerialPort> serial;
	// Set for a game controller opened by the name of its HID interface.
	std::shared_ptr<HidPort> hid;
	bool writable() const { return access & (0x40000000U | 0x10000000U | 0x2U | 0x4U); }
};

// A snapshot of a directory listing consumed by FindNextFile.
class FindObject : public KernelObject {
public:
	struct Entry {
		std::u16string name;
		uint32_t attributes;
		uint64_t creation, access, write, size;
		uint64_t allocation = 0;
		// The file's identifier on its volume (the host inode), for the directory classes that report it.
		uint64_t id = 0;
	};
	std::vector<Entry> entries;
	size_t next = 0;
	// The entries from `next` on the guest takes itself, once it asked for more than the first.
	std::unique_ptr<GuestListing> lent;
	// Held while an entry is taken, which calls served beside the turn do at once.
	std::mutex taking;
};

}
