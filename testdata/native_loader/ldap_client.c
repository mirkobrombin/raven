/* A small directory that this program keeps itself, on two ports of its own computer, and the client of wldap32.dll that asks it: elements of
 * BER, binds with a password and with the account of the program, searches whole and by pages, filters, changes, controls, references to the
 * other port, and what happens when the server leaves. The exit code is the line of the first check that failed. */
#include <winsock2.h>
#include <windows.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <winldap.h>
#include <winber.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { PEOPLE = 5, DER = 1 };

/* ---- the directory ---- */

static USHORT ports[2];
static SOCKET doors[2];
/* The last request of each kind as it came, and what the server does with the next one. */
static BYTE asked[4096];
static volatile LONG asked_size, pages, leave_next;

typedef struct {
	SOCKET socket;
	int which;
	CredHandle credentials;
	CtxtHandle context;
	BOOL has_context, signs;
} visitor;

static BOOL read_whole(SOCKET from, BYTE *out, int size)
{
	while (size) {
		const int got = recv(from, (char *)out, size, 0);
		if (got <= 0)
			return FALSE;
		out += got;
		size -= got;
	}
	return TRUE;
}

/* One message, out of its signature when the bind agreed on one. */
static int read_message(visitor *self, BYTE *out, int room)
{
	int size, head = 2, index;
	if (self->signs) {
		SecPkgContext_Sizes sizes;
		SecBuffer parts[2] = {{0, SECBUFFER_TOKEN, out}, {0, SECBUFFER_DATA, NULL}};
		SecBufferDesc all = {SECBUFFER_VERSION, 2, parts};
		if (!read_whole(self->socket, out, 4))
			return 0;
		size = out[2] << 8 | out[3];
		if (out[0] || out[1] || size > room || !read_whole(self->socket, out, size))
			return 0;
		QueryContextAttributesW(&self->context, SECPKG_ATTR_SIZES, &sizes);
		parts[0].cbBuffer = sizes.cbMaxSignature;
		parts[1].cbBuffer = size - sizes.cbMaxSignature;
		parts[1].pvBuffer = out + sizes.cbMaxSignature;
		if (VerifySignature(&self->context, &all, 0, NULL) != SEC_E_OK)
			return 0;
		memmove(out, parts[1].pvBuffer, parts[1].cbBuffer);
		return parts[1].cbBuffer;
	}
	if (!read_whole(self->socket, out, 2) || out[0] != 0x30)
		return 0;
	size = out[1];
	if (size & 0x80) {
		if (!read_whole(self->socket, out + 2, out[1] & 0x7f))
			return 0;
		head += out[1] & 0x7f;
		for (size = 0, index = 2; index < head; ++index)
			size = size << 8 | out[index];
	}
	return size <= room - head && read_whole(self->socket, out + head, size) ? head + size : 0;
}
