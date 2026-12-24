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

static void answer(visitor *self, BerElement *what)
{
	struct berval *bytes;
	if (ber_flatten(what, &bytes) == 0) {
		if (self->signs) {
			SecPkgContext_Sizes sizes;
			BYTE out[4096];
			SecBuffer parts[2] = {{0, SECBUFFER_TOKEN, out + 4}, {bytes->bv_len, SECBUFFER_DATA, NULL}};
			SecBufferDesc all = {SECBUFFER_VERSION, 2, parts};
			DWORD whole;
			QueryContextAttributesW(&self->context, SECPKG_ATTR_SIZES, &sizes);
			parts[0].cbBuffer = sizes.cbMaxSignature;
			parts[1].pvBuffer = out + 4 + sizes.cbMaxSignature;
			memcpy(parts[1].pvBuffer, bytes->bv_val, bytes->bv_len);
			MakeSignature(&self->context, 0, &all, 0);
			whole = sizes.cbMaxSignature + bytes->bv_len;
			out[0] = out[1] = 0;
			out[2] = (BYTE)(whole >> 8);
			out[3] = (BYTE)whole;
			send(self->socket, (char *)out, whole + 4, 0);
		} else {
			/* In two pieces, as networks bring them. */
			send(self->socket, bytes->bv_val, 5, 0);
			send(self->socket, bytes->bv_val + 5, bytes->bv_len - 5, 0);
		}
		ber_bvfree(bytes);
	}
	ber_free(what, 1);
}

static void result(visitor *self, int id, ULONG kind, int code, const char *said)
{
	BerElement *const out = ber_alloc_t(DER);
	ber_printf(out, "{it{ess}}", id, kind, code, "", said);
	answer(self, out);
}

/* ---- its answers ---- */

static void answer_bind(visitor *self, int id, BerElement *from)
{
	int version;
	char *name = NULL, *way = NULL;
	struct berval *secret = NULL;
	ULONG tag, size;
	ber_scanf(from, "{ia", &version, &name);
	tag = ber_peek_tag(from, &size);
	if (tag == 0x80) {
		ber_scanf(from, "O", &secret);
		if (!lstrcmpA(name, "cn=Ann,dc=raven") && !lstrcmpA(secret->bv_val, "s\xc3\xa9same"))
			result(self, id, LDAP_RES_BIND, LDAP_SUCCESS, "");
		else
			result(self, id, LDAP_RES_BIND, LDAP_INVALID_CREDENTIALS, "80090308: LdapErr: DSID-0C09, data 52e");
	} else {
		SecBuffer in = {0, SECBUFFER_TOKEN, NULL}, out = {0, SECBUFFER_TOKEN, NULL};
		SecBufferDesc from_client = {SECBUFFER_VERSION, 1, &in}, to_client = {SECBUFFER_VERSION, 1, &out};
		SECURITY_STATUS state;
		BerElement *const reply = ber_alloc_t(DER);
		struct berval step;
		TimeStamp until;
		ULONG agreed;
		ber_scanf(from, "{aO", &way, &secret);
		if (!self->has_context)
			AcquireCredentialsHandleW(NULL, (WCHAR *)L"Negotiate", SECPKG_CRED_INBOUND, NULL, NULL, NULL, NULL, &self->credentials, &until);
		in.cbBuffer = secret->bv_len;
		in.pvBuffer = secret->bv_val;
		state = AcceptSecurityContext(&self->credentials, self->has_context ? &self->context : NULL, &from_client, ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_INTEGRITY,
			SECURITY_NETWORK_DREP, &self->context, &to_client, &agreed, &until);
		self->has_context = TRUE;
		step.bv_len = out.pvBuffer ? out.cbBuffer : 0;
		step.bv_val = out.pvBuffer;
		ber_printf(reply, "{it{esstO}}", id, (ULONG)LDAP_RES_BIND, state == SEC_E_OK ? LDAP_SUCCESS : state == SEC_I_CONTINUE_NEEDED && !lstrcmpA(way, "GSS-SPNEGO") ?
			LDAP_SASL_BIND_IN_PROGRESS : LDAP_INVALID_CREDENTIALS, "", "", (ULONG)0x87, &step);
		answer(self, reply);
		self->signs = state == SEC_E_OK;
	}
	ldap_memfreeA(name);
	ldap_memfreeA(way);
	ber_bvfree(secret);
}

static void answer_entry(visitor *self, int id, int number)
{
	static const char *const names[PEOPLE] = {"cn=Ann,dc=raven", "cn=Bob,dc=raven", "cn=C\xc3\xa9line,dc=raven", "cn=Dan,dc=raven", "cn=Eve,dc=raven"};
	BerElement *const out = ber_alloc_t(DER);
	const struct berval picture = {4, (char *)"\0\1\2\xff"};
	ber_printf(out, "{it{s{", id, (ULONG)LDAP_RES_SEARCH_ENTRY, names[number]);
	ber_printf(out, "{s[ss]}", "mail", "one@raven.test", "two@raven.test");
	ber_printf(out, "{s[O]}{s[]}}}}", "jpegPhoto", &picture, "nothing");
	answer(self, out);
}
