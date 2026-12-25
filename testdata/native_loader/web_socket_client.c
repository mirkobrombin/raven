/* A WebSocket of WinHTTP against a server in a thread of the same program: the upgrade, whole and split messages both ways, a ping in the
 * middle of a message, the close from each side, and in the asynchronous mode a reading that waits while the program sends. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0602
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <wincrypt.h>

static SOCKET listener;
static int server_failed;

static int receive_all(SOCKET peer, BYTE *out, int size)
{
	for (int have = 0; have < size;) {
		const int got = recv(peer, (char *)out + have, size - have, 0);
		if (got <= 0)
			return 0;
		have += got;
	}
	return 1;
}

/* One masked frame of the client, unmasked, with its first byte; -1 when the connection ends or the frame is not masked. */
static int read_frame(SOCKET peer, BYTE *data, int *size)
{
	BYTE head[2], length[2], mask[4];
	if (!receive_all(peer, head, 2) || !(head[1] & 0x80))
		return -1;
	*size = head[1] & 0x7f;
	if (*size == 126) {
		if (!receive_all(peer, length, 2))
			return -1;
		*size = length[0] << 8 | length[1];
	}
	if (!receive_all(peer, mask, 4) || !receive_all(peer, data, *size))
		return -1;
	for (int index = 0; index < *size; ++index)
		data[index] ^= mask[index % 4];
	return head[0];
}

static void send_frame(SOCKET peer, BYTE first, const void *data, int size)
{
	static BYTE frame[8192];
	int at = 0;
	frame[at++] = first;
	if (size < 126) {
		frame[at++] = (BYTE)size;
	} else {
		frame[at++] = 126;
		frame[at++] = (BYTE)(size >> 8);
		frame[at++] = (BYTE)size;
	}
	CopyMemory(frame + at, data, size);
	send(peer, (const char *)frame, at + size, 0);
}

/* The proof that the server read the key of the request. */
static BOOL prove(const char *request, char *out, DWORD size)
{
	static const char header[] = "Sec-WebSocket-Key: ", tail[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	const char *key = request;
	BYTE digest[20];
	char text[128];
	int length = 0;
	BCRYPT_ALG_HANDLE algorithm;
	BCRYPT_HASH_HANDLE hash;
	while (*key && CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, key, sizeof header - 1, header, sizeof header - 1) != CSTR_EQUAL)
		++key;
	if (!*key)
		return FALSE;
	for (key += sizeof header - 1; *key != '\r'; ++key)
		text[length++] = *key;
	CopyMemory(text + length, tail, sizeof tail - 1);
	length += sizeof tail - 1;
	if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, NULL, 0) || BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0) ||
		BCryptHashData(hash, (BYTE *)text, length, 0) || BCryptFinishHash(hash, digest, sizeof digest, 0))
		return FALSE;
	BCryptDestroyHash(hash);
	BCryptCloseAlgorithmProvider(algorithm, 0);
	return CryptBinaryToStringA(digest, sizeof digest, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out, &size);
}
