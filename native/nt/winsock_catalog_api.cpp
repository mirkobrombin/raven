#include "kernel_context.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

// The providers Winsock tells programs about: the protocols and name spaces it has, and the calls that would install others.

namespace raven {

namespace {

constexpr uint32_t wsaeacces = 10013, wsaefault = 10014, wsaeinval = 10022, wsaeopnotsupp = 10045, wsaenobufs = 10055, wsaservice_not_found = 10108,
	wsatype_not_found = 10109;

struct Protocol {
	uint32_t service_flags, catalog;
	bool version6;
	int32_t type, protocol;
	uint32_t message_size;
	const char *name;
};
constexpr Protocol protocols[] = {
	{0x20066, 1001, false, 1, 6, 0, "MSAFD Tcpip [TCP/IP]"},
	{0x20609, 1002, false, 2, 17, 0xfff7, "MSAFD Tcpip [UDP/IP]"},
	{0x20066, 1003, true, 1, 6, 0, "MSAFD Tcpip [TCP/IPv6]"},
	{0x20609, 1004, true, 2, 17, 0xfff7, "MSAFD Tcpip [UDP/IPv6]"},
};
constexpr std::array<uint8_t, 16> provider4{0xa0, 0x1a, 0x0f, 0xe7, 0x8b, 0xab, 0xcf, 0x11, 0x8c, 0xa3, 0x00, 0x80, 0x5f, 0x48, 0xa1, 0x92};
constexpr std::array<uint8_t, 16> provider6{0xc0, 0xb0, 0xea, 0xf9, 0xd4, 0x26, 0xd0, 0x11, 0xbb, 0xbf, 0x00, 0xaa, 0x00, 0x6c, 0x34, 0xe4};

std::vector<uint8_t> describe_protocol(const Protocol &protocol, bool wide)
{
	std::vector<uint8_t> info(wide ? 628 : 372);
	const auto put = [&info](size_t at, uint32_t value) { std::memcpy(info.data() + at, &value, 4); };
	put(0, protocol.service_flags);
	put(16, 0x8);
	std::memcpy(info.data() + 20, (protocol.version6 ? provider6 : provider4).data(), 16);
	put(36, protocol.catalog);
	put(40, 1);
	put(72, 2);
	put(76, protocol.version6 ? 23 : 2);
	put(80, protocol.version6 ? 28 : 16);
	put(84, protocol.version6 ? 28 : 16);
	put(88, uint32_t(protocol.type));
	put(92, uint32_t(protocol.protocol));
	put(108, protocol.message_size);
	for (size_t at = 0; protocol.name[at]; ++at) {
		if (wide)
			info[116 + at * 2] = uint8_t(protocol.name[at]);
		else
			info[116 + at] = uint8_t(protocol.name[at]);
	}
	return info;
}

// WSAEnumProtocols(protocols, buffer, length): the base TCP and UDP providers of IPv4 and IPv6, each as a WSAPROTOCOL_INFO with
// the service flags, provider identifiers and names the Microsoft provider publishes; a list of protocol numbers narrows them.
void enumerate_protocols(ApiCall &call, bool wide)
{
	std::vector<int32_t> wanted;
	if (call[0])
		for (uint64_t at = call[0];; at += 4) {
			const auto value = call.load<int32_t>(at);
			if (!value || wanted.size() == 64)
				break;
			wanted.push_back(value);
		}
	std::vector<uint8_t> bytes;
	size_t count = 0;
	for (const auto &protocol : protocols) {
		if (call[0] && std::find(wanted.begin(), wanted.end(), protocol.protocol) == wanted.end())
			continue;
		const auto info = describe_protocol(protocol, wide);
		bytes.insert(bytes.end(), info.begin(), info.end());
		++count;
	}
	const uint32_t capacity = call[2] ? call.load<uint32_t>(call[2]) : 0;
	if (!call[2]) {
		call.fail(wsaefault, UINT64_MAX);
		return;
	}
	if (!call[1] || capacity < bytes.size()) {
		call.store<uint32_t>(call[2], uint32_t(bytes.size()));
		call.fail(wsaenobufs, UINT64_MAX);
		return;
	}
	call.write(call[1], bytes);
	call.ret(count);
}

}

void register_winsock_catalog_api(ApiRegistry &registry)
{
	registry.add("WSAEnumProtocolsW", 3, [](ApiCall &call) { enumerate_protocols(call, true); });
	registry.add("WSAEnumProtocolsA", 3, [](ApiCall &call) { enumerate_protocols(call, false); });
	// The calls for installers give the error through a pointer of their own. The catalogues of both widths hold the same providers.
	for (const auto *name : {"WSCEnumProtocols", "WSCEnumProtocols32"})
		registry.add(name, 4, [](ApiCall &call) {
			enumerate_protocols(call, true);
			if (call[3])
				call.store<uint32_t>(call[3], uint32_t(call.result) == UINT32_MAX ? call.last_error() : 0);
		});
	registry.add("WSCGetProviderPath", 4, [](ApiCall &call) {
		static constexpr std::u16string_view path = u"%SystemRoot%\\system32\\mswsock.dll";
		const auto answer = [&call](uint32_t error) {
			if (call[3])
				call.store<uint32_t>(call[3], error);
			call.ret(error ? UINT32_MAX : 0);
		};
		if (!call[0] || !call[1] || !call[2]) {
			answer(wsaefault);
			return;
		}
		const auto guid = call.read(call[0], 16);
		if (!std::equal(guid.begin(), guid.end(), provider4.begin()) && !std::equal(guid.begin(), guid.end(), provider6.begin())) {
			answer(wsaeinval);
			return;
		}
		const auto room = call.load<int32_t>(call[2]);
		call.store<int32_t>(call[2], int32_t(path.size() + 1));
		if (room > int32_t(path.size()))
			call.put_wide(call[1], path, size_t(room));
		answer(room > int32_t(path.size()) ? 0 : wsaefault);
	});
	// WSAEnumNameSpaceProviders(size, buffer): the DNS one alone, as WSANAMESPACE_INFO with its name behind it.
	for (const bool wide : {true, false})
		registry.add(wide ? "WSAEnumNameSpaceProvidersW" : "WSAEnumNameSpaceProvidersA", 2, [wide](ApiCall &call) {
			static constexpr std::array<uint8_t, 16> tcpip{0x40, 0x9d, 0x05, 0x22, 0x9e, 0x7e, 0xcf, 0x11, 0xae, 0x5a, 0x00, 0xaa, 0x00, 0xa7, 0x11, 0x2b};
			static constexpr std::string_view name = "Tcpip";
			const size_t record = call.pointer_width() == 4 ? 32 : 40, size = record + (name.size() + 1) * (wide ? 2 : 1);
			if (!call[0]) {
				call.fail(wsaefault, UINT64_MAX);
				return;
			}
			if (const auto room = call.load<uint32_t>(call[0]); !call[1] || room < size) {
				call.store<uint32_t>(call[0], uint32_t(size));
				call.fail(wsaefault, UINT64_MAX);
				return;
			}
			call.write(call[1], tcpip);
			call.store<uint32_t>(call[1] + 16, 12);
			call.store<uint32_t>(call[1] + 20, 1);
			call.store<uint32_t>(call[1] + 24, 0);
			call.store_pointer(call[1] + record - call.pointer_width(), call[1] + record);
			if (wide)
				call.put_wide(call[1] + record, std::u16string(name.begin(), name.end()), name.size() + 1);
			else
				call.put_narrow(call[1] + record, name, name.size() + 1);
			call.ret(1);
		});
	// The catalogue never changes: a program that waits for it to is told that it waits.
	registry.add("WSAProviderConfigChange", 3, [](ApiCall &call) { call.fail(call[1] ? 997 : wsaeinval, UINT64_MAX); });

	// ---- what only an administrator changes ----
	struct Refusal {
		const char *name;
		uint32_t arguments, error;
	};
	// These give the error through their last argument, or for the categories the last one as well.
	for (const auto &refusal : {Refusal{"WSCInstallProvider", 5, wsaeacces}, Refusal{"WSCInstallProvider64_32", 5, wsaeacces},
			Refusal{"WSCDeinstallProvider", 2, wsaeacces}, Refusal{"WSCSetApplicationCategory", 7, wsaeacces},
			Refusal{"WSCGetApplicationCategory", 6, wsaservice_not_found}, Refusal{"WSCGetProviderInfo", 6, wsaeinval}})
		registry.add(refusal.name, refusal.arguments, [refusal](ApiCall &call) {
			if (const uint64_t error = call[refusal.arguments - 1])
				call.store<uint32_t>(error, refusal.error);
			call.ret(UINT32_MAX);
		});
	// This one gives the error as its result.
	registry.add("WSCWriteProviderOrder", 2, [](ApiCall &call) { call.ret(wsaeacces); });
	for (const auto &refusal : {Refusal{"WSCInstallNameSpace", 5, wsaeacces}, Refusal{"WSCUnInstallNameSpace", 1, wsaeacces},
			Refusal{"WSCEnableNSProvider", 2, wsaeacces}, Refusal{"WSAInstallServiceClassA", 1, wsaeacces}, Refusal{"WSAInstallServiceClassW", 1, wsaeacces},
			Refusal{"WSARemoveServiceClass", 1, wsatype_not_found}, Refusal{"WSASetServiceA", 3, wsaservice_not_found},
			Refusal{"WSASetServiceW", 3, wsaservice_not_found}, Refusal{"WSAGetServiceClassInfoA", 4, wsatype_not_found},
			Refusal{"WSAGetServiceClassInfoW", 4, wsatype_not_found}, Refusal{"WSAGetServiceClassNameByClassIdA", 3, wsatype_not_found},
			Refusal{"WSAGetServiceClassNameByClassIdW", 3, wsatype_not_found}, Refusal{"WSANSPIoctl", 8, wsaeopnotsupp}})
		registry.add(refusal.name, refusal.arguments, [refusal](ApiCall &call) { call.fail(refusal.error, UINT64_MAX); });
}

}
