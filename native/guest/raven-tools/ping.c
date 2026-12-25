/* ping.exe: PING [-t] [-n count] [-l size] [-w timeout] [-a] [-i TTL] [-f] [-4 | -6] name, as its help describes. Batch files also use it to wait. The exit
   code is 0 when an answer came. */

#include <winsock2.h>
#include "tool.h"
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

static void put_address(struct Text *text, DWORD address)
{
	const BYTE *const parts = (const BYTE *)&address;
	for (int index = 0; index < 4; ++index) {
		if (index)
			text_char(text, L'.');
		put_number(text, parts[index], FALSE);
	}
}

static BOOL resolve(const WCHAR *name, DWORD *out)
{
	ADDRINFOW hints = {0}, *found = NULL;
	hints.ai_family = AF_INET;
	if (GetAddrInfoW(name, NULL, &hints, &found) || !found)
		return FALSE;
	*out = ((const struct sockaddr_in *)found->ai_addr)->sin_addr.S_un.S_addr;
	FreeAddrInfoW(found);
	return TRUE;
}

static const WCHAR *trouble(DWORD status)
{
	switch (status) {
	case IP_REQ_TIMED_OUT: return L"Request timed out.\r\n";
	case IP_DEST_NET_UNREACHABLE: return L"Destination net unreachable.\r\n";
	case IP_DEST_HOST_UNREACHABLE: return L"Destination host unreachable.\r\n";
	case IP_DEST_PORT_UNREACHABLE: return L"Destination port unreachable.\r\n";
	case IP_TTL_EXPIRED_TRANSIT: return L"TTL expired in transit.\r\n";
	case IP_PACKET_TOO_BIG: return L"Packet needs to be fragmented but DF set.\r\n";
	}
	return L"PING: transmit failed. General failure.\r\n";
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	const WCHAR *name = NULL;
	ULONGLONG count = 4, size = 32, wait = 4000, life = 128, number;
	BOOL endless = FALSE, whole = FALSE;
	WSADATA sockets;
	DWORD address, sent = 0, received = 0, shortest = MAXDWORD, longest = 0, all = 0;
	struct Text text = {0};
	start_tool();
	read_arguments(&arguments);
	for (DWORD index = 0; index < arguments.count; ++index) {
		const WCHAR *const one = arguments.items[index];
		if (!is_switch(one)) {
			name = one;
		} else if (switch_is(one, L"/T")) {
			endless = TRUE;
		} else if (switch_is(one, L"/F")) {
			whole = TRUE;
		} else if (switch_is(one, L"/N") || switch_is(one, L"/L") || switch_is(one, L"/W") || switch_is(one, L"/I") || switch_is(one, L"/S")) {
			if (index + 1 >= arguments.count || (!read_number(arguments.items[index + 1], &number) && !switch_is(one, L"/S"))) {
				text_put(&text, L"Value must be supplied for option ");
				text_put(&text, one);
				text_put(&text, L".\r\n");
				say_text(&text);
				ExitProcess(1);
			}
			++index;
			*(switch_is(one, L"/N") ? &count : switch_is(one, L"/L") ? &size : switch_is(one, L"/W") ? &wait : switch_is(one, L"/I") ? &life : &number) = number;
		} else if (!switch_is(one, L"/A") && !switch_is(one, L"/4") && !switch_is(one, L"/6")) {
			say(L"\r\nUsage: ping [-t] [-a] [-n count] [-l size] [-f] [-i TTL] [-w timeout] [-4] [-6] target_name\r\n");
			ExitProcess(!switch_is(one, L"/?"));
		}
	}
	if (!name || size > 65500) {
		say(name ? L"Bad value for option -l, valid range is from 0 to 65500.\r\n" : L"\r\nUsage: ping [-t] [-a] [-n count] [-l size] [-f] [-i TTL] [-w timeout] [-4] [-6] target_name\r\n");
		ExitProcess(1);
	}
	WSAStartup(MAKEWORD(2, 2), &sockets);
	if (!resolve(name, &address)) {
		text_put(&text, L"Ping request could not find host ");
		text_put(&text, name);
		text_put(&text, L". Please check the name and try again.\r\n");
		say_text(&text);
		ExitProcess(1);
	}
	const HANDLE echo = IcmpCreateFile();
	const DWORD room = (DWORD)(sizeof(ICMP_ECHO_REPLY) + size + 64);
	BYTE *const data = allocate((SIZE_T)size), *const reply = allocate(room);
	for (DWORD index = 0; index < size; ++index)
		data[index] = (BYTE)('a' + index % 23);
	text_put(&text, L"\r\nPinging ");
	text_put(&text, name);
	if (!digit(name[0])) {
		text_put(&text, L" [");
		put_address(&text, address);
		text_char(&text, L']');
	}
	text_put(&text, L" with ");
	put_number(&text, size, FALSE);
	text_put(&text, L" bytes of data:\r\n");
	say_text(&text);
	while (endless || sent < count) {
		IP_OPTION_INFORMATION options = {(UCHAR)life, 0, whole ? IP_FLAG_DF : 0, 0, NULL};
		const ICMP_ECHO_REPLY *const answer = (const ICMP_ECHO_REPLY *)reply;
		if (sent++)
			Sleep(1000);
		const DWORD got = echo == INVALID_HANDLE_VALUE ? 0 : IcmpSendEcho(echo, address, data, (WORD)size, &options, reply, room, (DWORD)wait);
		if (!got || answer->Status) {
			say(trouble(got ? answer->Status : echo == INVALID_HANDLE_VALUE ? IP_GENERAL_FAILURE : GetLastError()));
			continue;
		}
		++received;
		all += answer->RoundTripTime;
		shortest = min(shortest, answer->RoundTripTime);
		longest = max(longest, answer->RoundTripTime);
		text_put(&text, L"Reply from ");
		put_address(&text, answer->Address);
		text_put(&text, L": bytes=");
		put_number(&text, answer->DataSize, FALSE);
		text_put(&text, answer->RoundTripTime ? L" time=" : L" time<");
		put_number(&text, answer->RoundTripTime ? answer->RoundTripTime : 1, FALSE);
		text_put(&text, L"ms TTL=");
		put_number(&text, answer->Options.Ttl, FALSE);
		text_put(&text, L"\r\n");
		say_text(&text);
	}
	text_put(&text, L"\r\nPing statistics for ");
	put_address(&text, address);
	text_put(&text, L":\r\n    Packets: Sent = ");
	put_number(&text, sent, FALSE);
	text_put(&text, L", Received = ");
	put_number(&text, received, FALSE);
	text_put(&text, L", Lost = ");
	put_number(&text, sent - received, FALSE);
	text_put(&text, L" (");
	put_number(&text, sent ? (sent - received) * 100 / sent : 0, FALSE);
	text_put(&text, L"% loss),\r\n");
	if (received) {
		text_put(&text, L"Approximate round trip times in milli-seconds:\r\n    Minimum = ");
		put_number(&text, shortest, FALSE);
		text_put(&text, L"ms, Maximum = ");
		put_number(&text, longest, FALSE);
		text_put(&text, L"ms, Average = ");
		put_number(&text, all / received, FALSE);
		text_put(&text, L"ms\r\n");
	}
	say_text(&text);
	ExitProcess(!received);
	return 0;
}
