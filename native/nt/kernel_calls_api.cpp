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
		registry.handler(name)(inner);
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
			registry.handler(profile.base)(inner);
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

static void register_process_calls(ApiRegistry &registry, KernelContext &context)
{
	registry.add("CreateRemoteThreadEx", 8, [&registry](ApiCall &call) {
		// The attribute list may name processors and a class of priority, which are hints.
		auto inner = call.with({call[0], call[1], call[2], call[3], call[4], call[5], call[7]});
		registry.handler("CreateRemoteThread")(inner);
		call.ret(inner.result);
	});
	// The callback runs once on a thread of the pool, with nothing for the program to hold on to.
	registry.add("TrySubmitThreadpoolCallback", 3, [&registry](ApiCall &call) {
		if (call.process.serving()) {
			call.process.decline_served();
			return;
		}
		auto make = call.with({call[0], call[1], call[2]});
		registry.handler("CreateThreadpoolWork")(make);
		if (!make.result)
			return;
		for (const auto *name : {"SubmitThreadpoolWork", "CloseThreadpoolWork"}) {
			auto step = call.with({make.result});
			registry.handler(name)(step);
		}
		call.ret(1);
	});
	registry.add("GetProcessIdOfThread", 1, [&context](ApiCall &call) {
		const bool own = call[0] == UINT64_MAX - 1 || call[0] == 0xfffffffeULL || context.objects.object_as<ThreadObject>(call[0]);
		if (!own) {
			call.fail(error_invalid_handle);
			return;
		}
		call.ret(uint32_t(::getpid()));
	});
	// The program ends after its message, which a program with windows shows in a box.
	const auto fatal_exit = [&context](ApiCall &call, bool wide) {
		std::fprintf(stderr, "raven: the program ends: %s\n", (wide ? to_utf8(call.wide(call[1], 1024)) : call.narrow(call[1], 1024)).c_str());
		const uint64_t shown[] = {0, call[1], 0, 0x10 | 0x1000}, code[] = {3};
		uint64_t box = 0;
		try {
			box = context.modules.resolve(PEImport{"user32.dll", wide ? "MessageBoxW" : "MessageBoxA", 0, false, 0});
		} catch (const std::exception &) {
			box = 0;
		}
		if (box)
			if (const auto result = context.call(box, shown); result.stop != NativeStop::returned)
				throw result;
		throw context.call(context.modules.resolve(PEImport{"kernel32.dll", "ExitProcess", 0, false, 0}), code);
	};
	registry.add("FatalAppExitW", 2, [fatal_exit](ApiCall &call) { fatal_exit(call, true); });
	registry.add("FatalAppExitA", 2, [fatal_exit](ApiCall &call) { fatal_exit(call, false); });
	// Whether a program named without a folder is looked for in the current one: always for a name with a folder, and otherwise unless the
	// environment says no.
	const auto need_current = [&context](ApiCall &call, const std::u16string &name) {
		bool needed = true;
		if (name.find(u'\\') == std::u16string::npos && context.environment_block) {
			const auto block = context.environment_block();
			for (size_t at = 0; at < block.size() && block[at];) {
				const std::u16string_view entry(block.c_str() + at);
				constexpr std::u16string_view variable = u"NoDefaultCurrentDirectoryInExePath=";
				if (entry.size() >= variable.size() && equal_fold(entry.substr(0, variable.size()), variable))
					needed = false;
				at += entry.size() + 1;
			}
		}
		call.ret(needed);
	};
	registry.add("NeedCurrentDirectoryForExePathW", 1, [need_current](ApiCall &call) { need_current(call, call.wide(call[0])); });
	registry.add("NeedCurrentDirectoryForExePathA", 1, [need_current](ApiCall &call) { need_current(call, from_utf8(call.narrow(call[0]))); });
	// Beep(frequency, milliseconds) lasts as long as the tone would, in silence, as MessageBeep is silent.
	registry.add("Beep", 2, [&context](ApiCall &call) {
		if (call.u32(0) < 37 || call.u32(0) > 32767) {
			call.fail(error_invalid_parameter);
			return;
		}
		context.threads.block([] { return false; }, std::chrono::steady_clock::now() + std::chrono::milliseconds(call.u32(1)));
		call.ret(1);
	});
	// SpinCount follows the count, the depth, the owner and the semaphore of the section.
	registry.add("SetCriticalSectionSpinCount", 2, [](ApiCall &call) {
		const uint64_t field = call[0] + (call.pointer_width() == 4 ? 20 : 32);
		const uint64_t before = call.load_pointer(field);
		call.store_pointer(field, call.u32(1));
		call.ret(uint32_t(before));
	});
	// GMEM_ and LMEM_ flags with the lock count: a block that is not locked.
	registry.add("GlobalFlags", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("LocalFlags", 1, [](ApiCall &call) { call.ret(0); });

	// ---- what the computer is ----
	registry.add("GetFirmwareType", 1, [](ApiCall &call) {
		call.store<uint32_t>(call[0], 2);  // FirmwareTypeUefi
		call.ret(1);
	});
	registry.add("GetNumaNodeProcessorMask", 2, [](ApiCall &call) {
		if (call[0] & 0xff) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store<uint64_t>(call[1], processor_mask());
		call.ret(1);
	});
	// GROUP_AFFINITY: the mask, the group and three reserved words.
	registry.add("GetNumaNodeProcessorMaskEx", 2, [](ApiCall &call) {
		if (call[0] & 0xffff) {
			call.fail(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width();
		call.write(call[1], std::vector<uint8_t>(width + 8, 0));
		call.store_pointer(call[1], processor_mask());
		call.ret(1);
	});
	for (const bool extended : {false, true}) {
		registry.add(extended ? "GetNumaAvailableMemoryNodeEx" : "GetNumaAvailableMemoryNode", 2, [](ApiCall &call) {
			if (call[0] & 0xff) {
				call.fail(error_invalid_parameter);
				return;
			}
			call.store<uint64_t>(call[1], uint64_t(::sysconf(_SC_AVPHYS_PAGES)) * uint64_t(::sysconf(_SC_PAGESIZE)));
			call.ret(1);
		});
		registry.add(extended ? "GetNumaProximityNodeEx" : "GetNumaProximityNode", 2, [extended](ApiCall &call) {
			if (extended)
				call.store<uint16_t>(call[1], 0);
			else
				call.store<uint8_t>(call[1], 0);
			call.ret(1);
		});
	}
	registry.add("GetNumaNodeNumberFromHandle", 2, [](ApiCall &call) {
		call.store<uint16_t>(call[1], 0);
		call.ret(1);
	});
	// Data execution prevention is always on, and programs cannot turn it off.
	registry.add("GetSystemDEPPolicy", 0, [](ApiCall &call) { call.ret(1); });
	registry.add("GetProcessDEPPolicy", 3, [](ApiCall &call) {
		call.store<uint32_t>(call[1], 1);
		call.store<uint32_t>(call[2], 1);
		call.ret(1);
	});
	registry.add("GetProcessPriorityBoost", 2, [](ApiCall &call) {
		call.store<uint32_t>(call[1], 0);
		call.ret(1);
	});
	registry.add("IsSystemResumeAutomatic", 0, [](ApiCall &call) { call.ret(0); });
	registry.add("GetSystemFileCacheSize", 3, [](ApiCall &call) {
		call.store_pointer(call[0], 0x100000);
		call.store_pointer(call[1], call.pointer_width() == 4 ? 0x20000000ULL : 0x10000000000ULL);
		call.store<uint32_t>(call[2], 0);
		call.ret(1);
	});

	// ---- reports and snapshots of processes: none is taken ----
	registry.add("WerGetFlags", 2, [](ApiCall &call) {
		if (call[1])
			call.store<uint32_t>(call[1], 0);
		call.ret(call[1] ? 0 : 0x80070057U);
	});
	registry.add("ApplicationRecoveryInProgress", 1, [](ApiCall &call) {
		if (call[0])
			call.store<uint32_t>(call[0], 0);
		call.ret(call[0] ? 0 : 0x80070057U);
	});
	registry.add("ApplicationRecoveryFinished", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("PssCaptureSnapshot", 4, [](ApiCall &call) { call.ret(error_not_supported); });
	for (const auto &[name, arguments] : {std::pair{"PssFreeSnapshot", 2U}, std::pair{"PssQuerySnapshot", 4U}, std::pair{"PssWalkSnapshot", 5U},
			std::pair{"PssDuplicateSnapshot", 5U}, std::pair{"PssWalkMarkerCreate", 2U}, std::pair{"PssWalkMarkerFree", 1U}})
		registry.add(name, arguments, [](ApiCall &call) { call.ret(error_invalid_handle); });
	// The host keeps no page file for programs to list, and the pages of a working set are its own business.
	for (const auto *name : {"K32EnumPageFilesW", "K32EnumPageFilesA", "EnumPageFilesW", "EnumPageFilesA"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(1); });
	for (const std::string prefix : {"K32", ""}) {
		for (const char *name : {"EmptyWorkingSet", "InitializeProcessForWsWatch"})
			registry.add(prefix + name, 1, [](ApiCall &call) { call.ret(1); });
		registry.add(prefix + "QueryWorkingSet", 3, [](ApiCall &call) {
			if (call.u32(2) < call.pointer_width()) {
				call.fail(24);
				return;
			}
			call.store_pointer(call[1], 0);
			call.ret(1);
		});
		// No page fault of the program is told, as when none came since the last call.
		registry.add(prefix + "GetWsChanges", 3, [](ApiCall &call) {
			const auto width = call.pointer_width();
			if (!call[1] || call.u32(2) < width * 2) {
				call.fail(122);
				return;
			}
			call.fail(259);
		});
		// EnumDeviceDrivers(addresses, size, needed): programs are not shown what the host's kernel loaded.
		registry.add(prefix + "EnumDeviceDrivers", 3, [](ApiCall &call) {
			if (!call[2]) {
				call.fail(87);
				return;
			}
			call.store<uint32_t>(call[2], 0);
			call.ret(1);
		});
		for (const char *name : {"GetDeviceDriverBaseNameA", "GetDeviceDriverBaseNameW", "GetDeviceDriverFileNameA", "GetDeviceDriverFileNameW"})
			registry.add(prefix + name, 3, [](ApiCall &call) { call.fail(error_invalid_handle); });
	}
	registry.add("CheckTokenMembershipEx", 4, [&registry](ApiCall &call) {
		auto inner = call.with({call[0], call[1], call[3]});
		registry.handler("CheckTokenMembership")(inner);
		call.ret(inner.result);
	});
	// The heap of a 32-bit program is the host's: one, and nothing in it to visit. A 64-bit program's own answers these in the guest.
	registry.add("GetProcessHeaps", 2, [&context](ApiCall &call) {
		if (call.u32(0))
			call.store_pointer(call[1], context.environment.process_heap());
		call.ret(1);
	});
	registry.add("HeapLock", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("HeapUnlock", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("HeapWalk", 2, [](ApiCall &call) { call.fail(259); });
}

void register_kernel_calls_api(ApiRegistry &registry, KernelContext &context)
{
	register_file_calls(registry, context);
	register_process_calls(registry, context);
}

}
