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

static void answer_search(visitor *self, int id, BerElement *from)
{
	char *base = NULL, *mark = NULL, *identity = NULL;
	struct berval *value = NULL;
	int scope, first = 0, last = PEOPLE, size = 0;
	ULONG tag, left;
	BerElement *out;
	ber_scanf(from, "{ae", &base, &scope);
	ber_scanf(from, "xxxxxx}");
	tag = ber_peek_tag(from, &left);
	if (tag == 0xa0) {
		int critical;
		ber_scanf(from, "{{abO}}", &identity, &critical, &value);
		if (!lstrcmpA(identity, LDAP_PAGED_RESULT_OID_STRING)) {
			BerElement *const page = ber_init(value);
			ber_scanf(page, "{ia}", &size, &mark);
			first = *mark ? *mark - '0' : 0;
			last = min(first + size, PEOPLE);
			ber_free(page, 1);
			++pages;
		}
	}
	if (!lstrcmpA(base, "dc=nobody")) {
		result(self, id, LDAP_RES_SEARCH_RESULT, LDAP_NO_SUCH_OBJECT, "nobody");
	} else if (!lstrcmpA(base, "dc=slow")) {
		/* No answer at all. */
	} else if (self->which) {
		answer_entry(self, id, scope == LDAP_SCOPE_BASE ? 3 : 4);
		result(self, id, LDAP_RES_SEARCH_RESULT, LDAP_SUCCESS, "");
	} else if (!lstrcmpA(base, "dc=split")) {
		char there[80];
		answer_entry(self, id, 0);
		wsprintfA(there, "ldap://127.0.0.1:%u/dc=other%%2cdc=raven??base", ports[1]);
		out = ber_alloc_t(DER);
		ber_printf(out, "{it{s}}", id, (ULONG)LDAP_RES_REFERRAL, there);
		answer(self, out);
		answer_entry(self, id, 1);
		result(self, id, LDAP_RES_SEARCH_RESULT, LDAP_SUCCESS, "");
	} else if (!lstrcmpA(base, "dc=moved")) {
		char there[80];
		wsprintfA(there, "ldap://127.0.0.1:%u", ports[1]);
		out = ber_alloc_t(DER);
		ber_printf(out, "{it{esst{s}}}", id, (ULONG)LDAP_RES_SEARCH_RESULT, LDAP_REFERRAL, "", "", (ULONG)0xa3, there);
		answer(self, out);
	} else {
		for (; first < last; ++first)
			answer_entry(self, id, first);
		out = ber_alloc_t(DER);
		ber_printf(out, "{it{ess}", id, (ULONG)LDAP_RES_SEARCH_RESULT, LDAP_SUCCESS, "", "");
		if (size) {
			BerElement *const page = ber_alloc_t(DER);
			struct berval *bytes;
			char next[2] = {last < PEOPLE ? (char)('0' + last) : 0, 0};
			ber_printf(page, "{is}", PEOPLE, next);
			ber_flatten(page, &bytes);
			ber_printf(out, "t{{sO}}", (ULONG)0xa0, LDAP_PAGED_RESULT_OID_STRING, bytes);
			ber_bvfree(bytes);
			ber_free(page, 1);
		}
		ber_printf(out, "}");
		answer(self, out);
	}
	ldap_memfreeA(base);
	ldap_memfreeA(mark);
	ldap_memfreeA(identity);
	ber_bvfree(value);
}

static DWORD WINAPI serve(void *parameter)
{
	visitor self = {.which = (int)(INT_PTR)parameter & 1, .socket = (SOCKET)((UINT_PTR)parameter >> 1)};
	static BYTE rooms[8][4096];
	static volatile LONG used;
	BYTE *const room = rooms[InterlockedIncrement(&used) & 7];
	int size;
	while ((size = read_message(&self, room, 4096))) {
		struct berval whole = {size, (char *)room};
		BerElement *const from = ber_init(&whole);
		int id = 0;
		ULONG left, tag;
		ber_scanf(from, "{i", &id);
		tag = ber_peek_tag(from, &left);
		if (tag != LDAP_ABANDON_CMD && tag != LDAP_UNBIND_CMD && !self.which) {
			memcpy(asked, room, size);
			asked_size = size;
		}
		if (InterlockedExchange(&leave_next, FALSE))
			tag = LDAP_UNBIND_CMD;
		switch (tag) {
		case LDAP_BIND_CMD: answer_bind(&self, id, from); break;
		case LDAP_SEARCH_CMD: answer_search(&self, id, from); break;
		case LDAP_COMPARE_CMD: result(&self, id, LDAP_RES_COMPARE, LDAP_COMPARE_TRUE, ""); break;
		case LDAP_ADD_CMD: result(&self, id, LDAP_RES_ADD, LDAP_ALREADY_EXISTS, "there already"); break;
		case LDAP_MODIFY_CMD: result(&self, id, LDAP_RES_MODIFY, LDAP_SUCCESS, ""); break;
		case LDAP_DELETE_CMD: result(&self, id, LDAP_RES_DELETE, LDAP_SUCCESS, ""); break;
		case LDAP_MODRDN_CMD: result(&self, id, LDAP_RES_MODRDN, LDAP_SUCCESS, ""); break;
		case LDAP_EXTENDED_CMD: {
			BerElement *const out = ber_alloc_t(DER);
			ber_printf(out, "{it{essts}}", id, (ULONG)LDAP_RES_EXTENDED, LDAP_SUCCESS, "", "", (ULONG)0x8b, "u:ann");
			answer(&self, out);
			break;
		}
		}
		ber_free(from, 1);
		if (tag == LDAP_UNBIND_CMD)
			break;
	}
	closesocket(self.socket);
	return 0;
}

static DWORD WINAPI open_door(void *which)
{
	for (;;) {
		const SOCKET one = accept(doors[(INT_PTR)which], NULL, NULL);
		if (one == INVALID_SOCKET)
			return 0;
		CloseHandle(CreateThread(NULL, 0, serve, (void *)((UINT_PTR)one << 1 | (UINT_PTR)which), 0, NULL));
	}
}

static BOOL open_directory(void)
{
	WSADATA data;
	int index;
	if (WSAStartup(MAKEWORD(2, 2), &data))
		return FALSE;
	for (index = 0; index < 2; ++index) {
		SOCKADDR_IN place = {.sin_family = AF_INET, .sin_addr.s_addr = 0x0100007f};
		int size = sizeof place;
		doors[index] = socket(AF_INET, SOCK_STREAM, 0);
		if (bind(doors[index], (SOCKADDR *)&place, sizeof place) || listen(doors[index], 8) || getsockname(doors[index], (SOCKADDR *)&place, &size))
			return FALSE;
		ports[index] = ntohs(place.sin_port);
		CloseHandle(CreateThread(NULL, 0, open_door, (void *)(INT_PTR)index, 0, NULL));
	}
	return TRUE;
}

/* ---- the client ---- */

/* Whether the last request ends with these bytes. */
static BOOL asked_with(const void *bytes, int size) { return asked_size >= size && !memcmp(asked + asked_size - size, bytes, size); }
