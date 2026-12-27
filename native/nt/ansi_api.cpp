#include "ansi_api.h"
#include "text.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include <sys/mman.h>

namespace raven {

namespace {

// SetFileApisToOEM switches the file functions of the process to the OEM code page, as console programs do; the rest stay in ANSI.
std::atomic<bool> file_apis_oem{false};

bool file_function(std::string_view name)
{
	for (const std::string_view part : {"File", "Directory", "Path", "Drive", "Volume"})
		if (name.find(part) != name.npos)
			return true;
	return false;
}

uint32_t code_page_of(bool file)
{
	return file && file_apis_oem.load(std::memory_order_relaxed) ? system_oem_page() : system_ansi_page();
}

// How one ANSI API maps onto its wide twin: arguments that are zero-terminated input strings, an optional output buffer
// with the argument holding its capacity in characters, and an argument that receives a pointer into that buffer.
struct Adapter {
	const char *name;
	std::initializer_list<size_t> strings;
	int buffer = -1;
	int capacity = -1;
	int file_part = -1;
	// WIN32_FIND_DATA output at this argument.
	int find_data = -1;
	// When the flags argument has any of these bits the string argument is not text (an address, for example).
	int flag_argument = -1;
	uint32_t flag_mask = 0;
	// The buffer holds a list: strings each ended by a zero, the list by one more, as the profile calls return keys and sections.
	bool list = false;
	// An input list at this argument, in the same form, as WritePrivateProfileSection takes a section's lines.
	int input_list = -1;
	// A string argument below 0x10000 is an integer atom (MAKEINTATOM), passed on as it is.
	bool atoms = false;
	// What the call answers: the characters it put into the buffer, without the zero or with it, whether it did, or an HRESULT; the last
	// two go back unchanged.
	enum class Result { length, truth, status, size } result = Result::length;
	// The capacity argument points at the number of characters, which comes back as the number the buffer holds or needs.
	bool counted = false;
};

using Result = Adapter::Result;

// A buffer without a capacity argument has room for a path.
constexpr uint32_t path_capacity = 260;
// What the wide buffer begins with until the wide call writes to it: no character.
constexpr uint16_t untouched = 0xffff;

const Adapter adapters[] = {
	{"AddAtomA", {0}, -1, -1, -1, -1, -1, 0, false, -1, true},
	{"FindAtomA", {0}, -1, -1, -1, -1, -1, 0, false, -1, true},
	{"GlobalAddAtomA", {0}, -1, -1, -1, -1, -1, 0, false, -1, true},
	{"GlobalFindAtomA", {0}, -1, -1, -1, -1, -1, 0, false, -1, true},
	{"GetAtomNameA", {}, 1, 2},
	{"GlobalGetAtomNameA", {}, 1, 2},
	{"CreateFileA", {0}},
	{"GetFileAttributesA", {0}},
	{"GetFileAttributesExA", {0}},
	{"SetupDiGetClassDevsA", {1}},
	{"SetFileAttributesA", {0}},
	{"SetFileSecurityA", {0}},
	{"DeleteFileA", {0}},
	{"MoveFileA", {0, 1}},
	{"MoveFileExA", {0, 1}},
	{"MoveFileWithProgressA", {0, 1}},
	{"CopyFileA", {0, 1}},
	{"CreateDirectoryA", {0}},
	{"RemoveDirectoryA", {0}},
	{"FindFirstFileA", {0}, -1, -1, -1, 1},
	{"FindNextFileA", {}, -1, -1, -1, 1},
	{"GetModuleFileNameA", {}, 1, 2},
	{"SetEnvironmentVariableA", {0, 1}},
	{"GetCurrentDirectoryA", {}, 1, 0},
	{"SetCurrentDirectoryA", {0}},
	{"GetFullPathNameA", {0}, 2, 1, 3},
	{"GetFullPathNameTransactedA", {0}, 2, 1, 3},
	{"GetTempPathA", {}, 1, 0},
	{"GetTempPath2A", {}, 1, 0},
	{"GetLongPathNameA", {0}, 1, 2},
	{"GetLongPathNameTransactedA", {0}, 1, 2},
	{"CreateSymbolicLinkTransactedA", {0, 1}},
	{"CreateHardLinkTransactedA", {0, 1}},
	{"GetShortPathNameA", {0}, 1, 2},
	{.name = "ExpandEnvironmentStringsA", .strings = {0}, .buffer = 1, .capacity = 2, .result = Result::size},
	{"GetPrivateProfileStringA", {0, 1, 2, 5}, 3, 4, -1, -1, -1, 0, true},
	{"GetPrivateProfileSectionA", {0, 3}, 1, 2, -1, -1, -1, 0, true},
	{"GetPrivateProfileSectionNamesA", {2}, 0, 1, -1, -1, -1, 0, true},
	{"GetPrivateProfileIntA", {0, 1, 3}},
	{"WritePrivateProfileStringA", {0, 1, 2, 3}},
	{"WritePrivateProfileSectionA", {0, 2}, -1, -1, -1, -1, -1, 0, false, 1},
	// The structure at argument 2 is raw bytes of the caller's giving, the same in both forms, so only the names are text.
	{"GetPrivateProfileStructA", {0, 1, 4}},
	{"WritePrivateProfileStructA", {0, 1, 4}},
	{"GetDriveTypeA", {0}},
	{"FindActCtxSectionStringA", {3}},
	{"GetDateFormatA", {3}, 4, 5},
	{"GetTimeFormatA", {3}, 4, 5},
	{"GetDiskFreeSpaceA", {0}},
	{"GetDiskFreeSpaceExA", {0}},
	{"GetDiskSpaceInformationA", {0}, -1, -1, -1, -1, -1, 0, false, -1, false, Result::status},
	{"CryptAcquireContextA", {1, 2}},
	{"CreateMutexA", {2}},
	{"CreateEventA", {3}},
	{"CreateEventExA", {1}},
	{"CreateProcessA", {0, 1, 7}},
	{"CreateMailslotA", {0}},
	{"CreateNamedPipeA", {0}},
	{"WaitNamedPipeA", {0}},
	{"CreateSemaphoreA", {3}},
	{"CreateFileMappingA", {5}},
	{"OpenFileMappingA", {2}},
	{"OpenMutexA", {2}},
	{"OpenEventA", {2}},
	{"OpenSemaphoreA", {2}},
	{"SearchPathA", {0, 1, 2}, 4, 3, 5},
	{"GetModuleHandleExA", {1}, -1, -1, -1, -1, 0, 4},
	{"ShellExecuteA", {1, 2, 3, 4}},
	{"CallNamedPipeA", {0}},
	{"CopyFileExA", {0, 1}},
	{"CopyFileTransactedA", {0, 1}},
	{"CreateDirectoryTransactedA", {0, 1}},
	{"CreateFileTransactedA", {0}},
	{"DeleteFileTransactedA", {0}},
	{"MoveFileTransactedA", {0, 1}},
	{"RemoveDirectoryTransactedA", {0}},
	{"SetFileAttributesTransactedA", {0}},
	{"GetFileAttributesTransactedA", {0}},
	{"FindFirstFileExA", {0}, -1, -1, -1, 2},
	{"FindFirstChangeNotificationA", {0}},
	{"CreateHardLinkA", {0, 1}},
	{"CreateSymbolicLinkA", {0, 1}},
	{"ReplaceFileA", {0, 1, 2}},
	{"SetFileShortNameA", {1}},
	{.name = "FindFirstVolumeA", .strings = {}, .buffer = 0, .capacity = 1, .result = Result::truth},
	{.name = "FindNextVolumeA", .strings = {}, .buffer = 1, .capacity = 2, .result = Result::truth},
	{.name = "GetVolumeNameForVolumeMountPointA", .strings = {0}, .buffer = 1, .capacity = 2, .result = Result::truth},
	{.name = "FindFirstVolumeMountPointA", .strings = {0}, .buffer = 1, .capacity = 2, .result = Result::truth},
	{.name = "FindNextVolumeMountPointA", .strings = {}, .buffer = 1, .capacity = 2, .result = Result::truth},
	{.name = "GetVolumePathNameA", .strings = {0}, .buffer = 1, .capacity = 2, .result = Result::truth},
	{"CreateBoundaryDescriptorA", {0}},
	{"CreatePrivateNamespaceA", {2}},
	{"OpenPrivateNamespaceA", {1}},
	{"CreateMutexExA", {1}},
	{"CreateSemaphoreExA", {3}},
	{"OpenJobObjectA", {2}},
	{"CreateProcessAsUserA", {1, 2, 8}},
	{"CreateWindowStationA", {0}},
	{"OpenWindowStationA", {0}},
	{"CreateDesktopA", {0, 1}},
	{"OpenDesktopA", {0}},
	{"SetUserObjectInformationA", {}},
	{"FindWindowExA", {2, 3}, -1, -1, -1, -1, -1, 0, false, -1, true},
	{"CreateAcceleratorTableA", {}},
	{"CallMsgFilterA", {}},
	{"GetKeyNameTextA", {}, 1, 2},
	{"GetMenuStringA", {}, 2, 3},
	// The new item is text unless it is a bitmap, drawn by its owner or a separator.
	{"AppendMenuA", {3}, -1, -1, -1, -1, 1, 0x904},
	{"InsertMenuA", {4}, -1, -1, -1, -1, 2, 0x904},
	{"ModifyMenuA", {4}, -1, -1, -1, -1, 2, 0x904},
	{"GetCalendarInfoA", {}, 3, 4},
	{"SetCalendarInfoA", {3}, -1, -1, -1, -1, 2, 0x20000000},
	{"SetLocaleInfoA", {2}},
	{"AddFontResourceA", {0}},
	{"RemoveFontResourceA", {0}},
	{"AddFontResourceExA", {0}},
	{"RemoveFontResourceExA", {0}},
	{"ConvertStringSidToSidA", {0}},
	{"GetNamedSecurityInfoA", {0}},
	{"SetNamedSecurityInfoA", {0}},
	{"TreeResetNamedSecurityInfoA", {0}},
	{"TreeSetNamedSecurityInfoA", {0}},
	{"LogonUserA", {0, 1, 2}},
	{.name = "LookupPrivilegeNameA", .strings = {0}, .buffer = 2, .capacity = 3, .result = Result::truth, .counted = true},
	{.name = "GetUserNameExA", .strings = {}, .buffer = 1, .capacity = 2, .result = Result::truth, .counted = true},
	{.name = "GetUserProfileDirectoryA", .strings = {}, .buffer = 1, .capacity = 2, .result = Result::truth, .counted = true},
	{.name = "ExpandEnvironmentStringsForUserA", .strings = {1}, .buffer = 2, .capacity = 3, .result = Result::truth},
	{"RegDeleteKeyExA", {1}},
	{"RegDeleteKeyTransactedA", {1}},
	{"ChangeServiceConfigA", {4, 5, 8, 9, 10}, -1, -1, -1, -1, -1, 0, false, 7},
	{"AcquireCredentialsHandleA", {0, 1}},
	{"InitializeSecurityContextA", {2}},
	{"ImportSecurityContextA", {0}},
	{"SetContextAttributesA", {}},
	{"SetCredentialsAttributesA", {}},
	{"QueryCredentialsAttributesA", {}},
	{"IsDestinationReachableA", {0}},
	{"DragQueryFileA", {}, 2, 3},
	{"SHCreateDirectoryExA", {1}},
	{.name = "SHGetPathFromIDListA", .strings = {}, .buffer = 1, .result = Result::truth},
	{.name = "SHGetFolderPathAndSubDirA", .strings = {4}, .buffer = 5, .result = Result::status},
	{"PathIsUNCServerA", {0}},
	{"PathIsUNCServerShareA", {0}},
	{"PathIsContentTypeA", {0, 1}},
	{"PathIsSystemFolderA", {0}},
	{"PathIsLFNFileSpecA", {0}},
	{"StrToInt64ExA", {0}},
};

// Guest scratch that is released when the call returns.
class Scratch {
public:
	explicit Scratch(NativeProcess &process) : process(process) {}
	~Scratch()
	{
		for (const auto address : blocks)
			process.unmap_memory(address);
		if (piece)
			process.return_memory(piece);
	}
	// Cleared memory of the guest's. What fits comes from a piece the process keeps for these calls: mapping pages for each call and
	// taking them away again costs more than the call.
	uint64_t block(size_t bytes)
	{
		const size_t room = (bytes + 15) & ~size_t(15);
		if (room <= piece_size - used) {
			if (!piece)
				piece = process.lend_memory(piece_size);
			const auto address = piece + used;
			used += room;
			process.write_memory(address, std::vector<uint8_t>(room));
			return address;
		}
		const auto address = process.map_memory((bytes + 4095) & ~size_t(4095), PROT_READ | PROT_WRITE);
		blocks.push_back(address);
		return address;
	}
private:
	static constexpr size_t piece_size = 64 << 10;
	NativeProcess &process;
	std::vector<uint64_t> blocks;
	uint64_t piece = 0;
	size_t used = 0;
};

}

void register_temp_file_name(ApiRegistry &registry);

void register_ansi_adapters(ApiRegistry &registry)
{
	for (const auto &adapter : adapters) {
		if (registry.has(adapter.name))
			continue;
		std::string wide_name(adapter.name);
		wide_name.back() = 'W';
		const auto base = registry.find(wide_name);
		if (!base)
			continue;
		const auto [arguments, handler] = *base;
		// An adapter reaches what the handler it wraps reaches.
		registry.set_desktop(registry.desktop(wide_name));
		registry.add(adapter.name, arguments, [adapter, handler = handler, arguments = arguments](ApiCall &call) {
			const auto code_page = code_page_of(file_function(adapter.name));
			Scratch scratch(call.process);
			std::vector<uint64_t> words;
			for (size_t index = 0; index < arguments; ++index)
				words.push_back(call[index]);
			const bool text_arguments = adapter.flag_argument < 0 || !(uint32_t(words[size_t(adapter.flag_argument)]) & adapter.flag_mask);
			for (const auto index : adapter.strings) {
				if (!text_arguments || index >= words.size() || !words[index] || (adapter.atoms && words[index] < 0x10000))
					continue;
				const auto text = from_ansi(call.narrow(words[index]), code_page);
				const auto at = scratch.block((text.size() + 1) * 2);
				call.write(at, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(text.c_str()), (text.size() + 1) * 2));
				words[index] = at;
			}
			if (adapter.input_list >= 0 && words[size_t(adapter.input_list)]) {
				std::u16string joined;
				for (uint64_t at = words[size_t(adapter.input_list)]; joined.size() < 65536;) {
					const auto entry = call.narrow(at);
					if (entry.empty())
						break;
					joined += from_ansi(entry, code_page) + u'\0';
					at += entry.size() + 1;
				}
				joined.push_back(u'\0');
				const auto at = scratch.block(joined.size() * 2);
				call.write(at, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(joined.data()), joined.size() * 2));
				words[size_t(adapter.input_list)] = at;
			}
			uint64_t narrow_buffer = 0, wide_buffer = 0;
			uint32_t capacity = 0;
			if (adapter.buffer >= 0 && words[size_t(adapter.buffer)]) {
				narrow_buffer = words[size_t(adapter.buffer)];
				capacity = adapter.capacity < 0 ? path_capacity : uint32_t(words[size_t(adapter.capacity)]);
				if (adapter.counted)
					capacity = call.load<uint32_t>(words[size_t(adapter.capacity)]);
				wide_buffer = scratch.block((size_t(capacity) + 1) * 2);
				words[size_t(adapter.buffer)] = wide_buffer;
				if (adapter.result == Result::length)
					call.store<uint16_t>(wide_buffer, untouched);
			}
			uint64_t file_part = 0, wide_part = 0;
			if (adapter.file_part >= 0 && words[size_t(adapter.file_part)]) {
				file_part = words[size_t(adapter.file_part)];
				wide_part = scratch.block(8);
				words[size_t(adapter.file_part)] = wide_part;
			}
			uint64_t find_target = 0, find_wide = 0;
			if (adapter.find_data >= 0 && words[size_t(adapter.find_data)]) {
				find_target = words[size_t(adapter.find_data)];
				find_wide = scratch.block(592);
				words[size_t(adapter.find_data)] = find_wide;
			}
			ApiCall inner(call.process, call.environment, words);
			handler(inner);
			call.ret(inner.result);
			const bool with_zero = adapter.result == Result::size;
			if (adapter.result != Result::length && !with_zero) {
				const bool done = adapter.result == Result::status ? int32_t(inner.result) >= 0 : inner.result != 0;
				if (!wide_buffer || !done)
					return;
				const auto text = call.wide(wide_buffer, size_t(capacity) + 1);
				const auto narrow = to_ansi(text, code_page);
				// A counted buffer says how much it holds, with the terminator or without it as the wide call counts.
				if (adapter.counted) {
					const uint64_t count = call[size_t(adapter.capacity)];
					call.store<uint32_t>(count, uint32_t(call.load<uint32_t>(count) + narrow.size() - text.size()));
				}
				call.write(narrow_buffer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(narrow.c_str()), narrow.size() + 1));
				return;
			}
			if (adapter.list && wide_buffer && capacity) {
				// The list as it stands, its terminators included, in the program's code page.
				const auto raw = call.read(wide_buffer, (std::min<size_t>(inner.result, capacity - 1) + 1) * 2);
				std::u16string text(raw.size() / 2, u'\0');
				std::memcpy(text.data(), raw.data(), text.size() * 2);
				auto narrow = to_ansi(text, code_page);
				narrow.resize(std::min<size_t>(narrow.size(), capacity));
				call.write(narrow_buffer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(narrow.data()), narrow.size()));
				call.ret(inner.result);
			} else if (wide_buffer && inner.result && inner.result < uint64_t(capacity) + with_zero) {
				const auto text = call.wide(wide_buffer, capacity);
				const auto narrow = to_ansi(text, code_page);
				call.put_narrow(narrow_buffer, narrow, capacity);
				call.ret(narrow.size() + with_zero);
				if (file_part) {
					// The wide handler points into its own buffer; the same character of the narrow copy is what the caller gets.
					// The part is a pointer of the program's width: a 32-bit program's ends after four bytes.
					const auto part = call.load_pointer(wide_part);
					if (part >= wide_buffer && part < wide_buffer + (uint64_t(capacity) + 1) * 2)
						call.store_pointer(file_part, narrow_buffer +
							to_ansi(std::u16string_view(text).substr(0, size_t((part - wide_buffer) / 2)), code_page).size());
					else
						call.store_pointer(file_part, 0);
				}
			} else if (wide_buffer && capacity && !inner.result && !call.load<uint16_t>(wide_buffer)) {
				// A call that says it wrote nothing may still have emptied the buffer.
				call.write(narrow_buffer, std::vector<uint8_t>(1));
			}
			if (find_wide && inner.result) {
				// WIN32_FIND_DATAW and WIN32_FIND_DATAA agree up to the name fields.
				auto record = call.read(find_wide, 44);
				const auto name = call.wide(find_wide + 44, 260);
				const auto alternate = call.wide(find_wide + 44 + 520, 14);
				auto narrow_name = to_ansi(name, code_page), narrow_alternate = to_ansi(alternate, code_page);
				narrow_name.resize(260, '\0');
				narrow_alternate.resize(14, '\0');
				record.insert(record.end(), narrow_name.begin(), narrow_name.end());
				record.insert(record.end(), narrow_alternate.begin(), narrow_alternate.end());
				call.write(find_target, record);
			}
		});
	}
	registry.set_desktop(false);
}

void register_ansi_files(ApiRegistry &registry)
{
	register_temp_file_name(registry);
	registry.add("SetFileApisToOEM", 0, [](ApiCall &call) { file_apis_oem = true; call.ret(0); });
	registry.add("SetFileApisToANSI", 0, [](ApiCall &call) { file_apis_oem = false; call.ret(0); });
	registry.add("AreFileApisANSI", 0, [](ApiCall &call) { call.ret(file_apis_oem ? 0 : 1); });
}

// GetTempFileNameA: the wide twin creates the file; its answer is the unique number, and the name goes back in the program's code page
// into a buffer of MAX_PATH characters.
void register_temp_file_name(ApiRegistry &registry)
{
	const auto base = registry.find("GetTempFileNameW");
	if (!base || registry.has("GetTempFileNameA"))
		return;
	registry.add("GetTempFileNameA", 4, [handler = base->second](ApiCall &call) {
		Scratch scratch(call.process);
		const auto code_page = code_page_of(true);
		std::vector<uint64_t> words{call[0], call[1], call[2], 0};
		for (const size_t index : {size_t(0), size_t(1)}) {
			if (!words[index])
				continue;
			const auto text = from_ansi(call.narrow(words[index]), code_page);
			const auto at = scratch.block((text.size() + 1) * 2);
			call.write(at, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(text.c_str()), (text.size() + 1) * 2));
			words[index] = at;
		}
		words[3] = scratch.block(261 * 2);
		ApiCall inner(call.process, call.environment, words);
		handler(inner);
		call.ret(inner.result);
		if (inner.result && call[3])
			call.put_narrow(call[3], to_ansi(call.wide(words[3], 260), code_page), 260);
	});
}

void register_legacy_file_api(ApiRegistry &registry)
{
	constexpr uint64_t file_error = 0xffffffffULL;
	const auto create = registry.find("CreateFileA"), read = registry.find("ReadFile"), write = registry.find("WriteFile"),
		seek = registry.find("SetFilePointerEx"), full_path = registry.find("GetFullPathNameA"), remove = registry.find("DeleteFileA"),
		attributes = registry.find("GetFileAttributesA"), close = registry.find("CloseHandle");
	if (!create || !read || !write || !seek)
		return;
	const auto run = [](const std::pair<uint32_t, ApiHandler> &entry, ApiCall &call, std::vector<uint64_t> words) {
		words.resize(entry.first, 0);
		ApiCall inner(call.process, call.environment, std::move(words));
		entry.second(inner);
		return inner;
	};
	const auto invalid_handle = [](uint64_t value) { return value == UINT64_MAX || uint32_t(value) == 0xffffffffU; };
	registry.add("_lopen", 2, [=](ApiCall &call) {
		const uint32_t mode = call.u32(1);
		const uint32_t access = (mode & 3) == 0 ? 0x80000000U : (mode & 3) == 1 ? 0x40000000U : 0xc0000000U;
		// Share modes: compatibility and deny none share everything, deny write leaves reading, deny read leaves writing, exclusive shares nothing.
		const uint32_t share = (mode & 0x70) == 0x10 ? 0 : (mode & 0x70) == 0x20 ? 1 : (mode & 0x70) == 0x30 ? 2 : 3;
		const auto done = run(*create, call, {call[0], access, share, 0, 3, 0x80, 0});
		call.ret(invalid_handle(done.result) ? file_error : done.result);
	});
	// OpenFile: a file by name with the access and sharing bits of _lopen, created, tested for existence or deleted as the style asks; the
	// OFSTRUCT receives the full path and the error, if any.
	if (full_path && remove && attributes)
		registry.add("OpenFile", 3, [=](ApiCall &call) {
			constexpr uint32_t parse = 0x100, erase = 0x200, create_new = 0x1000, exist = 0x4000;
			const uint32_t style = call.u32(2);
			Scratch scratch(call.process);
			const auto path = scratch.block(128);
			const auto resolved = run(*full_path, call, {call[0], 128, path, 0});
			std::vector<uint8_t> record(136, 0);
			record[0] = 136;
			record[1] = 1;
			const auto text = resolved.result && resolved.result < 128 ? call.read(path, size_t(resolved.result)) : std::vector<uint8_t>{};
			std::copy(text.begin(), text.end(), record.begin() + 8);
			const auto finish = [&](uint64_t value, uint32_t error) {
				record[2] = uint8_t(error);
				record[3] = uint8_t(error >> 8);
				if (call[1])
					call.write(call[1], record);
				if (error)
					call.set_last_error(error);
				call.ret(value);
			};
			if (style & parse) {
				finish(0, 0);
				return;
			}
			if (style & erase) {
				const auto done = run(*remove, call, {path});
				finish(done.result ? 1 : file_error, done.result ? 0 : 2);
				return;
			}
			// A test for existence opens nothing: the file's attributes say whether it is there.
			if ((style & exist) && !(style & create_new)) {
				const auto done = run(*attributes, call, {path});
				finish(uint32_t(done.result) == 0xffffffffU ? file_error : 1, uint32_t(done.result) == 0xffffffffU ? 2 : 0);
				return;
			}
			const uint32_t mode = style & 3, sharing = style & 0x70;
			const uint32_t access = mode == 0 ? 0x80000000U : mode == 1 ? 0x40000000U : 0xc0000000U;
			const uint32_t share = sharing == 0x10 ? 0 : sharing == 0x20 ? 1 : sharing == 0x30 ? 2 : 3;
			const auto done = run(*create, call, {path, (style & create_new) ? 0xc0000000U : access, share, 0, (style & create_new) ? 2U : 3U, 0x80, 0});
			if (invalid_handle(done.result)) {
				finish(file_error, done.last_error() ? done.last_error() : 2);
				return;
			}
			// A file created only to be there is closed again, where the closing handler is a shared one.
			if ((style & exist) && close) {
				run(*close, call, {done.result});
				finish(1, 0);
				return;
			}
			finish(done.result, 0);
		});
	registry.add("_lcreat", 2, [=](ApiCall &call) {
		const auto done = run(*create, call, {call[0], 0xc0000000U, 0, 0, 2, uint64_t(call.u32(1) & 7) | 0x80, 0});
		call.ret(invalid_handle(done.result) ? file_error : done.result);
	});
	const auto transfer = [=](const std::pair<uint32_t, ApiHandler> &entry, ApiCall &call) {
		Scratch scratch(call.process);
		const auto count = scratch.block(8);
		const auto done = run(entry, call, {call[0], call[1], uint64_t(uint32_t(call.u32(2))), count, 0});
		call.ret(done.result ? uint64_t(call.load<uint32_t>(count)) : file_error);
	};
	registry.add("_lread", 3, [=](ApiCall &call) { transfer(*read, call); });
	registry.add("_hread", 3, [=](ApiCall &call) { transfer(*read, call); });
	registry.add("_lwrite", 3, [=](ApiCall &call) { transfer(*write, call); });
	registry.add("_hwrite", 3, [=](ApiCall &call) { transfer(*write, call); });
	registry.add("_llseek", 3, [=](ApiCall &call) {
		Scratch scratch(call.process);
		const auto position = scratch.block(8);
		const auto done = run(*seek, call, {call[0], uint64_t(int64_t(call.i32(1))), position, call.u32(2)});
		call.ret(done.result ? uint64_t(call.load<uint32_t>(position)) : file_error);
	});
	// The LZ functions read files packed by COMPRESS.EXE and plain files alike. Plain files are what Raven reads, type libraries and the
	// data of setups among them: the handle of a plain file is its file handle, read and moved in as with _lread and _llseek, and LZClose
	// closes it as _lclose does. The file opens with the access and sharing of the style's OF_ bits; the OFSTRUCT keeps the error, if any.
	const auto lz_open = [=](ApiCall &call, uint64_t name) {
		const uint32_t style = call.u32(2), mode = style & 3, sharing = style & 0x70;
		const uint32_t access = mode == 0 ? 0x80000000U : mode == 1 ? 0x40000000U : 0xc0000000U;
		const uint32_t share = sharing == 0x10 ? 0 : sharing == 0x20 ? 1 : sharing == 0x30 ? 2 : 3;
		const auto done = run(*create, call, {name, access, share, 0, 3, 0x80, 0});
		const bool failed = invalid_handle(done.result);
		const uint32_t error = failed ? (done.last_error() ? done.last_error() : 2) : 0;
		if (call[1]) {
			std::vector<uint8_t> record(136, 0);
			record[0] = 136;
			record[1] = 1;
			record[2] = uint8_t(error);
			record[3] = uint8_t(error >> 8);
			const auto text = call.narrow(name);
			std::copy_n(text.begin(), std::min<size_t>(text.size(), 127), record.begin() + 8);
			call.write(call[1], record);
		}
		call.ret(failed ? file_error : done.result);
	};
	registry.add("LZOpenFileA", 3, [=](ApiCall &call) { lz_open(call, call[0]); });
	registry.add("LZOpenFileW", 3, [=](ApiCall &call) {
		Scratch scratch(call.process);
		const auto name = scratch.block(261);
		call.put_narrow(name, to_ansi(call.wide(call[0], 260), system_ansi_page()), 260);
		lz_open(call, name);
	});
	registry.add("LZInit", 1, [](ApiCall &call) { call.ret(call[0]); });
	registry.add("LZRead", 3, [=](ApiCall &call) { transfer(*read, call); });
	registry.add("LZSeek", 3, [=](ApiCall &call) {
		Scratch scratch(call.process);
		const auto position = scratch.block(8);
		const auto done = run(*seek, call, {call[0], uint64_t(int64_t(call.i32(1))), position, call.u32(2)});
		call.ret(done.result ? uint64_t(call.load<uint32_t>(position)) : file_error);
	});
}

}
