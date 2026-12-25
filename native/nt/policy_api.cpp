#include "access_token.h"
#include "protected_data.h"
#include "record_block.h"
#include "registry.h"
#include "text.h"

#include <cstring>
#include <memory>

// What advapi32 says of the machine and its services as a whole: the local security policy and the secrets kept there, event tracing, the
// cryptographic providers, the lists of services, and the calls that need rights the user does not have.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_access_denied = 5, error_invalid_handle = 6, error_invalid_parameter = 87,
	error_invalid_name = 123,
	error_insufficient_buffer = 122, error_more_data = 234, error_no_more_items = 259, error_no_shutdown_in_progress = 1116, error_logon_failure = 1326,
	error_no_such_privilege = 1313, error_service_does_not_exist = 1060, error_trace_not_found = 4201, error_not_encrypted = 6007;
constexpr uint32_t status_access_denied = 0xc0000022, status_invalid_parameter = 0xc000000d, status_no_memory = 0xc0000017, status_not_found = 0xc0000034,
	status_no_more_entries = 0x8000001a;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.handler(name)(inner);
	return inner.result;
}

// Text for a caller that tells the characters its buffer holds and learns those the text takes, or needs with its end.
void answer_text(ApiCall &call, uint64_t buffer, uint64_t count, const std::u16string &text, bool wide)
{
	const uint32_t capacity = call.load<uint32_t>(count);
	if (!buffer || capacity <= text.size()) {
		call.store<uint32_t>(count, uint32_t(text.size() + 1));
		call.fail(error_insufficient_buffer);
		return;
	}
	if (wide)
		call.put_wide(buffer, text, capacity);
	else
		call.put_narrow(buffer, to_ansi(text, system_ansi_page()), capacity);
	call.store<uint32_t>(count, uint32_t(text.size()));
	call.ret(1);
}

// The text of an LSA_UNICODE_STRING.
std::u16string counted_text(ApiCall &call, uint64_t address)
{
	const size_t length = address ? call.load<uint16_t>(address) / 2 : 0;
	std::u16string text(length, 0);
	if (length)
		std::memcpy(text.data(), call.read(call.load_pointer(address + call.pointer_width()), length * 2).data(), length * 2);
	return text;
}

void register_policy(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	auto &allocator = context.allocator;
	// LsaQueryInformationPolicy(policy, class, information): the machine belongs to no domain, so its accounts are its own.
	registry.add("LsaQueryInformationPolicy", 3, [&registry, &allocator](ApiCall &call) {
		constexpr uint32_t primary_domain = 3, account_domain = 5, server_role = 6, dns_domain = 12, primary_server = 3;
		if (!call[2]) {
			call.ret(status_invalid_parameter);
			return;
		}
		const auto name = call.lend(std::vector<uint8_t>(512)), size = call.lend({0, 1, 0, 0});
		serve(registry, call, "GetComputerNameW", {name, size});
		const auto computer = call.wide(name);
		RecordBlock block(call.pointer_width());
		switch (call.u32(1)) {
		case primary_domain:
			block.counted(u"WORKGROUP");
			block.nothing();
			break;
		case account_domain:
			block.counted(computer);
			block.bytes(make_sid(5, {21, 1000, 1000, 1000}));
			break;
		case server_role:
			block.number(primary_server);
			break;
		case dns_domain:
			block.counted(u"WORKGROUP");
			block.counted(u"");
			block.counted(u"");
			block.numbers({0, 0, 0, 0});
			block.nothing();
			break;
		default:
			call.ret(status_access_denied);
			return;
		}
		const auto made = block.place(call, allocator);
		call.store_pointer(call[2], made);
		call.ret(made ? 0 : status_no_memory);
	});
	registry.add("LsaSetInformationPolicy", 3, [](ApiCall &call) { call.ret(status_access_denied); });
	registry.add("LsaEnumerateAccountRights", 4, [](ApiCall &call) { call.ret(status_not_found); });
	registry.add("LsaEnumerateAccountsWithUserRight", 4, [](ApiCall &call) { call.ret(status_no_more_entries); });
	// The secrets a program leaves with the system: sealed in the prefix's registry, where the next run finds them.
	const std::u16string secrets = u"SECURITY\\Policy\\Secrets";
	registry.add("LsaStorePrivateData", 3, [&hive, secrets](ApiCall &call) {
		const auto name = counted_text(call, call[1]);
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (name.empty() || hive.create(0x80000002, secrets, key, disposition)) {
			call.ret(status_invalid_parameter);
			return;
		}
		uint32_t status = 0;
		if (call[2]) {
			const auto secret = counted_text(call, call[2]);
			const std::span plain(reinterpret_cast<const uint8_t *>(secret.data()), secret.size() * 2);
			status = hive.set(key, name, 3, seal_data(plain, {}));
		} else {
			status = hive.remove_value(key, name);
		}
		hive.close(key);
		call.ret(!status ? 0 : status == error_file_not_found ? status_not_found : status_access_denied);
	});
	registry.add("LsaRetrievePrivateData", 3, [&hive, &allocator, secrets](ApiCall &call) {
		uint64_t key = 0;
		uint32_t type = 0;
		std::vector<uint8_t> sealed;
		if (!hive.open(0x80000002, secrets, key)) {
			hive.query(key, counted_text(call, call[1]), type, sealed);
			hive.close(key);
		}
		const auto plain = sealed.empty() ? std::nullopt : open_data(sealed, {});
		if (!plain) {
			call.store_pointer(call[2], 0);
			call.ret(status_not_found);
			return;
		}
		std::u16string secret(plain->size() / 2, 0);
		std::memcpy(secret.data(), plain->data(), secret.size() * 2);
		RecordBlock block(call.pointer_width());
		block.counted(secret);
		const auto made = block.place(call, allocator);
		call.store_pointer(call[2], made);
		call.ret(made ? 0 : status_no_memory);
	});
}

void register_tracing(ApiRegistry &registry)
{
	// No session collects events, so writing one succeeds and reaches nobody.
	for (const auto &[name, count] : {std::pair<const char *, uint32_t>{"EventWrite", 5}, {"EventWriteString", 6}, {"EventWriteEx", 10}, {"TraceMessage", 0},
			{"TraceMessageVa", 6}, {"TraceEventInstance", 5}})
		registry.add(name, count, [](ApiCall &call) { call.ret(0); });
	registry.add("GetTraceLoggerHandle", 1, [](ApiCall &call) { call.fail(error_invalid_handle, UINT64_MAX); });
	registry.add("GetTraceEnableLevel", 2, [](ApiCall &call) { call.fail(error_invalid_handle); });
	registry.add("GetTraceEnableFlags", 2, [](ApiCall &call) { call.fail(error_invalid_handle); });
	for (const char *name : {"OpenTraceW", "OpenTraceA"})
		registry.add(name, 1, [](ApiCall &call) { call.fail(error_trace_not_found, UINT64_MAX); });
	registry.add("ProcessTrace", 4, [](ApiCall &call) { call.ret(error_invalid_handle); });
	registry.add("CloseTrace", 2, [](ApiCall &call) { call.ret(error_invalid_handle); });
	registry.add("EnableTraceEx2", 11, [](ApiCall &call) { call.ret(error_trace_not_found); });
	registry.add("CloseEventLog", 1, [](ApiCall &call) { call.fail(error_invalid_handle); });
}

void register_crypto_providers(ApiRegistry &registry)
{
	struct Provider {
		uint32_t type;
		const char16_t *name, *type_name;
	};
	static constexpr Provider providers[] = {
		{1, u"Microsoft Base Cryptographic Provider v1.0", u"RSA Full (Signature and Key Exchange)"},
		{1, u"Microsoft Enhanced Cryptographic Provider v1.0", nullptr},
		{1, u"Microsoft Strong Cryptographic Provider", nullptr},
		{24, u"Microsoft Enhanced RSA and AES Cryptographic Provider", u"RSA Full and AES"}};
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		// Both give the size of the name in bytes, with its end.
		const auto answer = [wide](ApiCall &call, uint32_t type, const std::u16string &name) {
			const uint32_t size = uint32_t(name.size() + 1) * (wide ? 2 : 1), capacity = call.load<uint32_t>(call[5]);
			if (call[3])
				call.store<uint32_t>(call[3], type);
			call.store<uint32_t>(call[5], size);
			if (call[4] && capacity < size) {
				call.fail(error_more_data);
				return;
			}
			if (call[4] && wide)
				call.put_wide(call[4], name, size / 2);
			else if (call[4])
				call.put_narrow(call[4], to_ansi(name, system_ansi_page()), size);
			call.ret(1);
		};
		registry.add("CryptEnumProviders" + letter, 6, [answer](ApiCall &call) {
			if (call[1] || call.u32(2) || !call[5])
				call.fail(error_invalid_parameter);
			else if (call.u32(0) >= std::size(providers))
				call.fail(error_no_more_items);
			else
				answer(call, providers[call.u32(0)].type, providers[call.u32(0)].name);
		});
		registry.add("CryptEnumProviderTypes" + letter, 6, [answer](ApiCall &call) {
			uint32_t left = call.u32(0);
			for (const auto &provider : providers)
				if (call[5] && provider.type_name && !left--) {
					answer(call, provider.type, provider.type_name);
					return;
				}
			call.fail(call[5] ? error_no_more_items : error_invalid_parameter);
		});
	}
}

void register_service_lists(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		// EnumServicesStatus(manager, type, state, services, size, needed, returned, resume): the records of the later call without the process.
		registry.add("EnumServicesStatus" + letter, 8, [&registry, &allocator = context.allocator, letter, wide](ApiCall &call) {
			const size_t width = call.pointer_width(), unit = wide ? 2 : 1;
			const size_t long_record = width == 8 ? 56 : 44, record = width == 8 ? 48 : 36;
			constexpr uint32_t room = 1 << 20;
			// The records hold addresses, so they are read from memory of the program.
			const auto release = [&allocator](uint64_t *block) { allocator.release(*block); };
			uint64_t buffer = allocator.allocate(room, true);
			const std::unique_ptr<uint64_t, decltype(release)> held(buffer ? &buffer : nullptr, release);
			const auto needed = call.lend(std::vector<uint8_t>(4)), count = call.lend(std::vector<uint8_t>(4));
			if (!buffer || !serve(registry, call, "EnumServicesStatusEx" + letter, {call[0], 0, call[1], call[2], buffer, room, needed, count, 0, 0}))
				return;
			const uint32_t total = call.load<uint32_t>(count), first = call[7] ? call.load<uint32_t>(call[7]) : 0;
			const auto text = [&](uint64_t address) {
				std::vector<uint8_t> bytes(((wide ? call.wide(address).size() : call.narrow(address).size()) + 1) * unit);
				return call.read(address, bytes.size());
			};
			struct Entry {
				std::vector<uint8_t> name, display, status;
			};
			std::vector<Entry> entries;
			size_t used = 0, rest = 0;
			for (uint32_t index = first; index < total; ++index) {
				const auto at = buffer + index * long_record;
				Entry entry{text(call.load_pointer(at)), text(call.load_pointer(at + width)), call.read(at + 2 * width, 28)};
				const size_t size = record + entry.name.size() + entry.display.size();
				if (rest || !call[3] || used + size > call.u32(4)) {
					rest += size;
					continue;
				}
				used += size;
				entries.push_back(std::move(entry));
			}
			uint64_t strings = call[3] + entries.size() * record;
			for (size_t index = 0; index < entries.size(); ++index) {
				const auto at = call[3] + index * record;
				const auto &entry = entries[index];
				call.store_pointer(at, strings);
				call.write(strings, entry.name);
				call.store_pointer(at + width, strings + entry.name.size());
				call.write(strings + entry.name.size(), entry.display);
				call.write(at + 2 * width, entry.status);
				strings += entry.name.size() + entry.display.size();
			}
			call.store<uint32_t>(call[5], uint32_t(rest));
			call.store<uint32_t>(call[6], uint32_t(entries.size()));
			if (call[7])
				call.store<uint32_t>(call[7], rest ? first + uint32_t(entries.size()) : 0);
			if (rest)
				call.fail(error_more_data);
			else
				call.ret(1);
		});
		// The services here name no others they need.
		registry.add("EnumDependentServices" + letter, 6, [](ApiCall &call) {
			call.store<uint32_t>(call[4], 0);
			call.store<uint32_t>(call[5], 0);
			call.ret(1);
		});
		registry.add("GetServiceKeyName" + letter, 4, [&hive, wide](ApiCall &call) {
			const auto wanted = wide ? call.wide(call[1], 256) : from_ansi(call.narrow(call[1], 256), system_ansi_page());
			uint64_t services = 0;
			std::u16string name, found;
			if (!hive.open(0x80000002, u"SYSTEM\\CurrentControlSet\\Services", services)) {
				for (uint32_t index = 0; found.empty() && !hive.enum_key(services, index, name); ++index) {
					uint64_t key = 0;
					uint32_t type = 0;
					std::vector<uint8_t> data;
					if (hive.open(services, name, key))
						continue;
					hive.query(key, u"DisplayName", type, data);
					hive.close(key);
					std::u16string display(data.size() / 2, 0);
					std::memcpy(display.data(), data.data(), display.size() * 2);
					display = display.substr(0, display.find(u'\0'));
					if (equal_fold(display.empty() ? name : display, wanted))
						found = name;
				}
				hive.close(services);
			}
			if (found.empty())
				call.fail(error_service_does_not_exist);
			else
				answer_text(call, call[2], call[3], found, wide);
		});
	}
	// The database of services is never locked for long: whoever asks gets the lock.
	registry.add("LockServiceDatabase", 1, [](ApiCall &call) { call.ret(call[0]); });
	registry.add("UnlockServiceDatabase", 1, [](ApiCall &call) { call.ret(call[0] != 0); });
	registry.add("QueryServiceLockStatusW", 4, [](ApiCall &call) {
		const size_t width = call.pointer_width();
		const std::vector<uint8_t> status(3 * width);
		call.store<uint32_t>(call[3], uint32_t(status.size()));
		if (call.u32(2) < status.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[1], status);
		call.ret(1);
	});
}

void register_refusals(ApiRegistry &registry, KernelContext &context)
{
	// The machine is the host's: a program does not turn it off.
	for (const auto &[name, count] : {std::pair<const char *, uint32_t>{"InitiateSystemShutdownW", 5}, {"InitiateSystemShutdownA", 5}, {"InitiateSystemShutdownExW", 6},
			{"InitiateSystemShutdownExA", 6}})
		registry.add(name, count, [](ApiCall &call) { call.fail(error_access_denied); });
	registry.add("ExitWindowsEx", 2, [](ApiCall &call) { call.fail(error_access_denied); });
	// Nor does it name the host's volumes.
	for (const char *name : {"SetVolumeLabelW", "SetVolumeLabelA"})
		registry.add(name, 2, [](ApiCall &call) { call.fail(error_access_denied); });
	for (const char *name : {"AbortSystemShutdownW", "AbortSystemShutdownA"})
		registry.add(name, 1, [](ApiCall &call) { call.fail(error_no_shutdown_in_progress); });
	// There is no other account to log on as.
	registry.add("LogonUserExW", 10, [](ApiCall &call) { call.fail(error_logon_failure); });
	registry.add("CreateProcessWithLogonW", 11, [](ApiCall &call) { call.fail(error_logon_failure); });
	// The host's file systems encrypt no file for a user.
	for (const char *name : {"FileEncryptionStatusW", "FileEncryptionStatusA"})
		registry.add(name, 2, [](ApiCall &call) {
			constexpr uint32_t not_supported = 8;
			call.store<uint32_t>(call[1], not_supported);
			call.ret(1);
		});
	registry.add("EncryptionDisable", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("OpenEncryptedFileRawW", 3, [](ApiCall &call) { call.ret(error_not_encrypted); });
	registry.add("CloseEncryptedFileRaw", 1, [](ApiCall &) {});
	// No context to read or write such a file with was ever given.
	for (const char *name : {"ReadEncryptedFileRaw", "WriteEncryptedFileRaw"})
		registry.add(name, 3, [](ApiCall &call) { call.ret(error_invalid_handle); });
	// The users and recovery agents of a file, and what copies them to another: a file that is there is not encrypted.
	const auto unencrypted = [&context](ApiCall &call) {
		const auto file = context.paths.resolve(call.wide(call[0]));
		call.ret(!file ? error_invalid_name : file->exists ? error_not_encrypted : file->parent_exists ? error_file_not_found : error_path_not_found);
	};
	for (const char *name : {"QueryUsersOnEncryptedFile", "QueryRecoveryAgentsOnEncryptedFile"})
		registry.add(name, 2, [unencrypted](ApiCall &call) {
			if (call[1])
				call.store_pointer(call[1], 0);
			unencrypted(call);
		});
	for (const char *name : {"AddUsersToEncryptedFile", "RemoveUsersFromEncryptedFile"})
		registry.add(name, 2, unencrypted);
	registry.add("DuplicateEncryptionInfoFile", 5, unencrypted);
	registry.add("FreeEncryptionCertificateHashList", 1, [](ApiCall &) {});
}

}

void register_policy_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	register_policy(registry, context, hive);
	register_tracing(registry);
	register_crypto_providers(registry);
	register_service_lists(registry, context, hive);
	register_refusals(registry, context);
	registry.add("LookupPrivilegeDisplayNameW", 5, [](ApiCall &call) {
		static const std::pair<std::u16string_view, const char16_t *> texts[] = {
			{u"SeAssignPrimaryTokenPrivilege", u"Replace a process level token"}, {u"SeLockMemoryPrivilege", u"Lock pages in memory"},
			{u"SeIncreaseQuotaPrivilege", u"Adjust memory quotas for a process"}, {u"SeTcbPrivilege", u"Act as part of the operating system"},
			{u"SeSecurityPrivilege", u"Manage auditing and security log"}, {u"SeTakeOwnershipPrivilege", u"Take ownership of files or other objects"},
			{u"SeLoadDriverPrivilege", u"Load and unload device drivers"}, {u"SeSystemtimePrivilege", u"Change the system time"},
			{u"SeIncreaseBasePriorityPrivilege", u"Increase scheduling priority"}, {u"SeBackupPrivilege", u"Back up files and directories"},
			{u"SeRestorePrivilege", u"Restore files and directories"}, {u"SeShutdownPrivilege", u"Shut down the system"}, {u"SeDebugPrivilege", u"Debug programs"},
			{u"SeAuditPrivilege", u"Generate security audits"}, {u"SeSystemEnvironmentPrivilege", u"Modify firmware environment values"},
			{u"SeChangeNotifyPrivilege", u"Bypass traverse checking"}, {u"SeRemoteShutdownPrivilege", u"Force shutdown from a remote system"},
			{u"SeUndockPrivilege", u"Remove computer from docking station"}, {u"SeManageVolumePrivilege", u"Perform volume maintenance tasks"},
			{u"SeImpersonatePrivilege", u"Impersonate a client after authentication"}, {u"SeCreateGlobalPrivilege", u"Create global objects"},
			{u"SeIncreaseWorkingSetPrivilege", u"Increase a process working set"}, {u"SeTimeZonePrivilege", u"Change the time zone"},
			{u"SeCreateSymbolicLinkPrivilege", u"Create symbolic links"}};
		const auto name = call.wide(call[1], 128);
		for (const auto &[known, text] : texts)
			if (equal_fold(known, name)) {
				if (call[4])
					call.store<uint32_t>(call[4], 0x409);
				answer_text(call, call[2], call[3], text, true);
				return;
			}
		call.fail(error_no_such_privilege);
	});
}

}
