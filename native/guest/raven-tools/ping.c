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
