#include "file_objects.h"
#include "kernel_context.h"
#include "text.h"
#include "threads.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

// The calls of kernel32 that stand on other calls, and those about things this system does not have or keeps to itself.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_not_supported = 50, error_invalid_parameter = 87, error_not_found = 1168,
	error_privilege_not_held = 1314;

uint32_t processor_count() { return uint32_t(std::clamp(::sysconf(_SC_NPROCESSORS_ONLN), 1L, 64L)); }

uint64_t processor_mask()
{
	const uint32_t count = processor_count();
	return count == 64 ? UINT64_MAX : (uint64_t(1) << count) - 1;
}

}

static void register_file_calls(ApiRegistry &registry, KernelContext &context)
{
	// The answer of another call with these arguments.
	const auto ask = [&registry](ApiCall &call, const char *name, std::vector<uint64_t> words) {
		auto inner = call.with(std::move(words));
		registry.find(name)->second(inner);
		return inner.result;
	};
	// CopyFile2(from, to, parameters) answers an HRESULT. Its progress routine has a form of its own and is not called.
	registry.add("CopyFile2", 3, [ask](ApiCall &call) {
		const uint32_t flags = call[2] ? call.load<uint32_t>(call[2] + 4) : 0;
		const uint64_t cancel = call[2] ? call.load_pointer(call[2] + 8) : 0;
		call.ret(ask(call, "CopyFileExW", {call[0], call[1], 0, 0, cancel, flags & 0xffff}) ? 0 : 0x80070000U | (call.last_error() & 0xffff));
	});
	// The attributes of the folder taken as the model are the ones every new folder gets here.
	registry.add("CreateDirectoryExW", 3, [ask](ApiCall &call) { call.ret(ask(call, "CreateDirectoryW", {call[1], call[2]})); });
	registry.add("CreateDirectoryExA", 3, [ask](ApiCall &call) { call.ret(ask(call, "CreateDirectoryA", {call[1], call[2]})); });
	// Opens a file for its properties or its first bytes, runs the work on the descriptor and closes it again.
	const auto with_file = [ask, &context](ApiCall &call, bool wide, uint32_t access, auto &&work) {
		const uint64_t handle = ask(call, wide ? "CreateFileW" : "CreateFileA", {call[0], access, 7, 0, 3, 0x02000000, 0});
		const auto file = context.objects.object_as<FileObject>(handle);
		if (!file)
			return false;
		work(file->descriptor);
		context.objects.close(handle);
		return true;
	};
	for (const bool wide : {true, false}) {
		// The bytes the file takes on the disk, the high half through the pointer.
		registry.add(wide ? "GetCompressedFileSizeW" : "GetCompressedFileSizeA", 2, [with_file, wide](ApiCall &call) {
			uint64_t size = 0;
			if (!with_file(call, wide, 0x80, [&size](int descriptor) {
					struct stat status{};
					if (!::fstat(descriptor, &status))
						size = uint64_t(status.st_blocks) * 512;
				})) {
				call.ret(UINT32_MAX);
				return;
			}
			if (call[1])
				call.store<uint32_t>(call[1], uint32_t(size >> 32));
			call.set_last_error(0);
			call.ret(uint32_t(size));
		});
		// SCS_32BIT_BINARY, SCS_DOS_BINARY, SCS_WOW_BINARY or SCS_64BIT_BINARY; anything else is no program.
		registry.add(wide ? "GetBinaryTypeW" : "GetBinaryTypeA", 2, [with_file, wide](ApiCall &call) {
			std::optional<uint32_t> type;
			if (!with_file(call, wide, 0x80000000U, [&type](int descriptor) {
					uint8_t header[64] = {}, signature[26] = {};
					if (::pread(descriptor, header, sizeof header, 0) != ssize_t(sizeof header) || header[0] != 'M' || header[1] != 'Z')
						return;
					uint32_t offset;
					std::memcpy(&offset, header + 60, 4);
					const bool read = ::pread(descriptor, signature, sizeof signature, off_t(offset)) == ssize_t(sizeof signature);
					if (read && !std::memcmp(signature, "PE\0\0", 4)) {
						// A library is no program; the magic number of the optional header tells the width.
						if (!(signature[23] & 0x20))
							type = signature[24] == 0x0b && signature[25] == 0x02 ? 6 : 0;
					} else {
						type = read && signature[0] == 'N' && signature[1] == 'E' ? 2 : 1;
					}
				}))
				return;
			if (!type || !call[1]) {
				call.fail(type ? error_invalid_parameter : 193);
				return;
			}
			call.store<uint32_t>(call[1], *type);
			call.ret(1);
		});
	}
	// win.ini, the file in the Windows folder that the calls without a file name read and write.
	struct ProfileCall {
		const char *name, *base;
		uint32_t arguments;
		bool wide;
	};
	for (const auto &profile : {ProfileCall{"GetProfileStringW", "GetPrivateProfileStringW", 5, true}, ProfileCall{"GetProfileStringA", "GetPrivateProfileStringA", 5, false},
			ProfileCall{"GetProfileIntW", "GetPrivateProfileIntW", 3, true}, ProfileCall{"GetProfileIntA", "GetPrivateProfileIntA", 3, false},
			ProfileCall{"GetProfileSectionW", "GetPrivateProfileSectionW", 3, true}, ProfileCall{"GetProfileSectionA", "GetPrivateProfileSectionA", 3, false},
			ProfileCall{"WriteProfileStringW", "WritePrivateProfileStringW", 3, true}, ProfileCall{"WriteProfileStringA", "WritePrivateProfileStringA", 3, false},
			ProfileCall{"WriteProfileSectionW", "WritePrivateProfileSectionW", 2, true}, ProfileCall{"WriteProfileSectionA", "WritePrivateProfileSectionA", 2, false}})
		registry.add(profile.name, profile.arguments, [&registry, &context, profile](ApiCall &call) {
			std::vector<uint64_t> words;
			for (uint32_t at = 0; at < profile.arguments; ++at)
				words.push_back(call[at]);
			const uint64_t file = context.allocator.allocate(16);
			if (profile.wide)
				call.put_wide(file, u"win.ini", 8);
			else
				call.put_narrow(file, "win.ini", 8);
			words.push_back(file);
			auto inner = call.with(std::move(words));
			registry.find(profile.base)->second(inner);
			context.allocator.release(file);
			call.ret(inner.result);
		});
	// Drives, mount points and the length of a file beyond its data are the administrator's to set.
	struct Refusal {
		const char *name;
		uint32_t arguments, error;
	};
	for (const auto &refusal : {Refusal{"DefineDosDeviceW", 3, error_access_denied}, Refusal{"DefineDosDeviceA", 3, error_access_denied},
			Refusal{"SetVolumeMountPointW", 2, error_access_denied}, Refusal{"SetVolumeMountPointA", 2, error_access_denied},
			Refusal{"DeleteVolumeMountPointW", 1, error_access_denied}, Refusal{"DeleteVolumeMountPointA", 1, error_access_denied},
			Refusal{"SetFileValidData", 3, error_privilege_not_held}, Refusal{"SetSystemTime", 1, error_privilege_not_held},
			Refusal{"SetLocalTime", 1, error_privilege_not_held}, Refusal{"SetTimeZoneInformation", 1, error_privilege_not_held},
			Refusal{"SetSystemPowerState", 2, error_privilege_not_held}, Refusal{"SetSystemFileCacheSize", 3, error_privilege_not_held},
			Refusal{"SetComputerNameExW", 2, error_access_denied}, Refusal{"AllocateUserPhysicalPages", 3, error_privilege_not_held},
			Refusal{"FreeUserPhysicalPages", 3, error_invalid_parameter}, Refusal{"MapUserPhysicalPages", 3, error_invalid_parameter},
			Refusal{"SetFirmwareEnvironmentVariableW", 4, error_privilege_not_held}, Refusal{"GetFirmwareEnvironmentVariableW", 4, error_privilege_not_held},
			// No program is debugged by another here, and no thread waits in a call that another could cancel.
			Refusal{"DebugActiveProcess", 1, error_access_denied}, Refusal{"DebugBreakProcess", 1, error_access_denied},
			Refusal{"DebugActiveProcessStop", 1, error_invalid_parameter}, Refusal{"DebugSetProcessKillOnExit", 1, error_invalid_handle},
			Refusal{"WaitForDebugEvent", 2, error_invalid_handle}, Refusal{"WaitForDebugEventEx", 2, error_invalid_handle},
			Refusal{"ContinueDebugEvent", 3, error_invalid_parameter}, Refusal{"CancelSynchronousIo", 1, error_not_found},
			Refusal{"Wow64GetThreadContext", 2, error_invalid_parameter}, Refusal{"Wow64SetThreadContext", 2, error_invalid_parameter},
			Refusal{"GetThreadSelectorEntry", 3, error_not_supported}})
		registry.add(refusal.name, refusal.arguments, [error = refusal.error](ApiCall &call) { call.fail(error); });
	// Tape drives answer their error instead of setting it; there is none to have a handle to.
	for (const auto &[name, arguments] : {std::pair{"PrepareTape", 3U}, std::pair{"EraseTape", 3U}, std::pair{"WriteTapemark", 4U}, std::pair{"CreateTapePartition", 4U},
			std::pair{"GetTapeStatus", 1U}, std::pair{"GetTapeParameters", 4U}, std::pair{"SetTapeParameters", 3U}, std::pair{"GetTapePosition", 5U},
			std::pair{"SetTapePosition", 6U}})
		registry.add(name, arguments, [](ApiCall &call) { call.ret(error_invalid_handle); });
}
