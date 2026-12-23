#include <winsock2.h>
#include <windows.h>
#include <wininet.h>

// WinINet against servers of this program's own on the loopback address: HTTP with cookies, redirects, credentials, a proxy, compressed
// answers, uploads in parts and moves inside an answer, in the synchronous and the asynchronous mode, closing a request that waits; FTP
// with files and listings; the cache, URLs and times. Returns 0, or the line of the check that failed.
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static int length_of(const char *text) { return lstrlenA(text); }

static const char *find(const char *text, const char *part)
{
	for (; *text; ++text) {
		int index = 0;
		while (part[index] && text[index] == part[index])
			++index;
		if (!part[index])
			return text;
	}
	return NULL;
}

static int starts(const char *text, const char *part) { return find(text, part) == text; }

static SOCKET listen_on(WORD *port)
{
	struct sockaddr_in address = {AF_INET};
	int length = sizeof address;
	const SOCKET made = socket(AF_INET, SOCK_STREAM, 0);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(made, (struct sockaddr *)&address, sizeof address) || listen(made, 8) || getsockname(made, (struct sockaddr *)&address, &length))
		return INVALID_SOCKET;
	*port = ntohs(address.sin_port);
	return made;
}

static void send_text(SOCKET peer, const char *text) { send(peer, text, length_of(text), 0); }

// ---- the HTTP server ----

static SOCKET http_listener;
static HANDLE slow_reached;

static void answer(SOCKET peer, const char *head, const char *body, int size)
{
	char line[64];
	wsprintfA(line, "Content-Length: %d\r\n", size);
	send_text(peer, "HTTP/1.1 ");
	send_text(peer, head);
	send_text(peer, line);
	send_text(peer, "Connection: close\r\n\r\n");
	send(peer, body, size, 0);
}

static void answer_text(SOCKET peer, const char *head, const char *body) { answer(peer, head, body, length_of(body)); }

// Answers a header's value, up to the end of its line, or "none".
static void echo(SOCKET peer, const char *request, const char *header)
{
	char value[256] = "none";
	const char *at = find(request, header);
	if (at) {
		int length = 0;
		for (at += length_of(header); at[length] != '\r' && length < 255; ++length)
			value[length] = at[length];
		value[length] = 0;
	}
	answer_text(peer, "200 OK\r\n", value);
}
