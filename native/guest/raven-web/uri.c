/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.Foundation.Uri: an absolute URI, parsed and canonicalized by urlmon's IUri, as on Windows. Its parts are IUri's properties:
 * the query and fragment with their '?' and '#', the port the scheme implies when none is given. A string that is no absolute URI is
 * refused with E_INVALIDARG. */
#include "web.h"
#include <urlmon.h>

/* IUriRuntimeClassWithAbsoluteCanonicalUri, which the MinGW headers lack: identifier from Microsoft's published metadata. */
static const IID IID_uri_canonical = {0x758d9661, 0x221c, 0x480f, {0xa3, 0x39, 0x50, 0x65, 0x66, 0x73, 0xf4, 0x6f}};

typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory uri_factory_class;
typedef __x_ABI_CWindows_CFoundation_CIUriEscapeStatics uri_escape_class;

struct uri {
	struct winrt_object base;
	struct winrt_interface uri, canonical, stringable;
	IUri *parsed;
};

static struct uri *uri_of(void *iface) { return (struct uri *)winrt_object_of(iface); }

static void uri_destroy(struct winrt_object *object) { ((struct uri *)object)->parsed->lpVtbl->Release(((struct uri *)object)->parsed); }

/* A string property of the parsed URI, as an HSTRING. */
static HRESULT property(void *iface, Uri_PROPERTY which, HSTRING *out)
{
	BSTR text = NULL;
	if (!out)
		return E_POINTER;
	HRESULT result = uri_of(iface)->parsed->lpVtbl->GetPropertyBSTR(uri_of(iface)->parsed, which, &text, 0);
	if (SUCCEEDED(result))
		result = winrt_string_n(text, SysStringLen(text), out);
	SysFreeString(text);
	return result;
}

static HRESULT STDMETHODCALLTYPE uri_absolute(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_ABSOLUTE_URI, out); }
static HRESULT STDMETHODCALLTYPE uri_display(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_DISPLAY_URI, out); }
static HRESULT STDMETHODCALLTYPE uri_domain(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_DOMAIN, out); }
static HRESULT STDMETHODCALLTYPE uri_extension(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_EXTENSION, out); }
static HRESULT STDMETHODCALLTYPE uri_fragment(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_FRAGMENT, out); }
static HRESULT STDMETHODCALLTYPE uri_host(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_HOST, out); }
static HRESULT STDMETHODCALLTYPE uri_password(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_PASSWORD, out); }
static HRESULT STDMETHODCALLTYPE uri_path(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_PATH, out); }
static HRESULT STDMETHODCALLTYPE uri_query(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_QUERY, out); }
static HRESULT STDMETHODCALLTYPE uri_raw(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_RAW_URI, out); }
static HRESULT STDMETHODCALLTYPE uri_scheme(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_SCHEME_NAME, out); }
static HRESULT STDMETHODCALLTYPE uri_user(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_USER_NAME, out); }

static HRESULT STDMETHODCALLTYPE uri_query_parsed(void *iface, void **out)
{
	HSTRING query = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = property(iface, Uri_PROPERTY_QUERY, &query);
	if (SUCCEEDED(result)) {
		UINT32 length;
		const WCHAR *characters = winrt_text(query, &length);
		result = decoder_create(characters, length, out);
	}
	WindowsDeleteString(query);
	return result;
}

static HRESULT STDMETHODCALLTYPE uri_port(void *iface, INT32 *out)
{
	DWORD port = 0;
	if (!out)
		return E_POINTER;
	HRESULT result = uri_of(iface)->parsed->lpVtbl->GetPort(uri_of(iface)->parsed, &port);
	*out = SUCCEEDED(result) ? (INT32)port : 0;
	return result == S_FALSE ? S_OK : result;
}

static HRESULT STDMETHODCALLTYPE uri_suspicious(void *iface, boolean *out)
{
	if (!out)
		return E_POINTER;
	*out = FALSE;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE uri_equals(void *iface, uri_class *other, boolean *out)
{
	HSTRING mine = NULL, theirs = NULL;
	INT32 order = 1;
	if (!out)
		return E_POINTER;
	*out = FALSE;
	if (!other)
		return S_OK;
	HRESULT result = uri_absolute(iface, &mine);
	if (SUCCEEDED(result))
		result = uri_text(other, &theirs);
	if (SUCCEEDED(result))
		result = WindowsCompareStringOrdinal(mine, theirs, &order);
	*out = SUCCEEDED(result) && !order;
	WindowsDeleteString(mine);
	WindowsDeleteString(theirs);
	return result;
}

static HRESULT wrap(IUri *parsed, uri_class **out);

static HRESULT STDMETHODCALLTYPE uri_combine(void *iface, HSTRING relative, uri_class **out)
{
	IUri *combined = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = CoInternetCombineUrlEx(uri_of(iface)->parsed, winrt_text(relative, NULL), 0, &combined, 0);
	if (FAILED(result))
		return E_INVALIDARG;
	result = wrap(combined, out);
	combined->lpVtbl->Release(combined);
	return result;
}

static HRESULT STDMETHODCALLTYPE uri_canonical(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_ABSOLUTE_URI, out); }
static HRESULT STDMETHODCALLTYPE uri_display_iri(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_DISPLAY_URI, out); }
static HRESULT STDMETHODCALLTYPE uri_string(void *iface, HSTRING *out) { return property(iface, Uri_PROPERTY_ABSOLUTE_URI, out); }

static const __x_ABI_CWindows_CFoundation_CIUriRuntimeClassVtbl uri_table = {WINRT_INSPECTABLE, (void *)uri_absolute, (void *)uri_display,
	(void *)uri_domain, (void *)uri_extension, (void *)uri_fragment, (void *)uri_host, (void *)uri_password, (void *)uri_path,
	(void *)uri_query, (void *)uri_query_parsed, (void *)uri_raw, (void *)uri_scheme, (void *)uri_user, (void *)uri_port,
	(void *)uri_suspicious, (void *)uri_equals, (void *)uri_combine};
static const struct {
	void *query, *add_ref, *release, *iids, *name, *trust, *canonical, *display_iri;
} canonical_table = {WINRT_INSPECTABLE, uri_canonical, uri_display_iri};
static const __x_ABI_CWindows_CFoundation_CIStringableVtbl uri_stringable_table = {WINRT_INSPECTABLE, (void *)uri_string};
static const struct winrt_entry uri_entries[] = {
	WINRT_ENTRY(struct uri, uri, IID___x_ABI_CWindows_CFoundation_CIUriRuntimeClass), WINRT_ENTRY(struct uri, canonical, IID_uri_canonical),
	WINRT_ENTRY(struct uri, stringable, IID___x_ABI_CWindows_CFoundation_CIStringable), WINRT_END};
static const struct winrt_class uri_kind = {L"Windows.Foundation.Uri", uri_entries, uri_destroy};

static HRESULT wrap(IUri *parsed, uri_class **out)
{
	struct uri *self = winrt_new(&uri_kind, sizeof(*self), NULL);
	if (!self)
		return E_OUTOFMEMORY;
	self->uri.table = &uri_table;
	self->canonical.table = &canonical_table;
	self->stringable.table = &uri_stringable_table;
	parsed->lpVtbl->AddRef(parsed);
	self->parsed = parsed;
	*out = (void *)&self->uri;
	return S_OK;
}

HRESULT uri_create(const WCHAR *text, UINT32 length, uri_class **out)
{
	IUri *parsed = NULL;
	WCHAR *copy;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!length)
		return E_INVALIDARG;
	if (!(copy = WINRT_ALLOC(((size_t)length + 1) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	memcpy(copy, text, length * sizeof(WCHAR));
	HRESULT result = CreateUri(copy, Uri_CREATE_CANONICALIZE | Uri_CREATE_NO_DECODE_EXTRA_INFO, 0, &parsed);
	WINRT_FREE(copy);
	if (FAILED(result))
		return E_INVALIDARG;
	result = wrap(parsed, out);
	parsed->lpVtbl->Release(parsed);
	return result;
}

HRESULT uri_text(uri_class *uri, HSTRING *out) { return uri->lpVtbl->get_AbsoluteUri(uri, out); }

/* The factory: IActivationFactory (which cannot make one without a string), IUriRuntimeClassFactory and IUriEscapeStatics. */
struct factory {
	struct winrt_object base;
	struct winrt_interface activation, create, escape;
};

static HRESULT STDMETHODCALLTYPE factory_activate(void *iface, IInspectable **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE factory_create(void *iface, HSTRING text, uri_class **out)
{
	UINT32 length;
	const WCHAR *characters = winrt_text(text, &length);
	return uri_create(characters, length, out);
}

static HRESULT STDMETHODCALLTYPE factory_relative(void *iface, HSTRING base, HSTRING relative, uri_class **out)
{
	uri_class *absolute = NULL;
	HRESULT result = factory_create(iface, base, &absolute);
	if (SUCCEEDED(result)) {
		result = absolute->lpVtbl->CombineUri(absolute, relative, out);
		absolute->lpVtbl->Release(absolute);
	}
	return result;
}

/* Percent-encoding of one component (RFC 3986, 2.1): what is not unreserved is escaped as UTF-8 octets. */
static HRESULT STDMETHODCALLTYPE escape_component(void *iface, HSTRING text, HSTRING *out)
{
	static const char digits[] = "0123456789ABCDEF";
	UINT32 length, bytes;
	const WCHAR *characters = winrt_text(text, &length);
	char *utf8 = winrt_utf8(characters, length, &bytes);
	WCHAR *escaped = utf8 ? WINRT_ALLOC(((size_t)bytes * 3 + 1) * sizeof(WCHAR)) : NULL;
	if (!escaped) {
		WINRT_FREE(utf8);
		return E_OUTOFMEMORY;
	}
	UINT32 used = 0;
	for (UINT32 index = 0; index < bytes; ++index) {
		const unsigned char octet = (unsigned char)utf8[index];
		if ((octet >= 'A' && octet <= 'Z') || (octet >= 'a' && octet <= 'z') || (octet >= '0' && octet <= '9') || octet == '-' ||
			octet == '.' || octet == '_' || octet == '~')
			escaped[used++] = octet;
		else {
			escaped[used++] = '%';
			escaped[used++] = digits[octet >> 4];
			escaped[used++] = digits[octet & 15];
		}
	}
	const HRESULT result = winrt_string_n(escaped, used, out);
	WINRT_FREE(escaped);
	WINRT_FREE(utf8);
	return result;
}

static int hex_value(WCHAR character)
{
	return character >= '0' && character <= '9' ? character - '0' : character >= 'a' && character <= 'f' ? character - 'a' + 10 :
		character >= 'A' && character <= 'F' ? character - 'A' + 10 : -1;
}

/* The text with its percent escapes decoded as UTF-8 octets; the other characters are taken as they are. */
static HRESULT unescape(const WCHAR *characters, UINT32 length, HSTRING *out)
{
	UINT32 used = 0, wide;
	/* Escapes are UTF-8 octets; the other characters are taken as they are. */
	char *octets = WINRT_ALLOC((size_t)length * 3 + 1);
	if (!octets)
		return E_OUTOFMEMORY;
	for (UINT32 index = 0; index < length; ++index) {
		if (characters[index] == '%' && index + 2 < length && hex_value(characters[index + 1]) >= 0 && hex_value(characters[index + 2]) >= 0) {
			octets[used++] = (char)(hex_value(characters[index + 1]) * 16 + hex_value(characters[index + 2]));
			index += 2;
		} else {
			UINT32 bytes;
			char *piece = winrt_utf8(characters + index, IS_HIGH_SURROGATE(characters[index]) && index + 1 < length ? 2 : 1, &bytes);
			if (!piece) {
				WINRT_FREE(octets);
				return E_OUTOFMEMORY;
			}
			memcpy(octets + used, piece, bytes);
			used += bytes;
			index += IS_HIGH_SURROGATE(characters[index]) && index + 1 < length;
			WINRT_FREE(piece);
		}
	}
	WCHAR *decoded = winrt_utf16(octets, used, &wide);
	WINRT_FREE(octets);
	if (!decoded)
		return E_OUTOFMEMORY;
	const HRESULT result = winrt_string_n(decoded, wide, out);
	WINRT_FREE(decoded);
	return result;
}

static HRESULT STDMETHODCALLTYPE unescape_component(void *iface, HSTRING text, HSTRING *out)
{
	UINT32 length;
	const WCHAR *characters = winrt_text(text, &length);
	return unescape(characters, length, out);
}

/* Windows.Foundation.WwwFormUrlDecoderEntry: one name-value pair of a query. */
typedef __x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderEntry pair_class;
typedef __FIVectorView_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry pairs_class;

struct pair {
	struct winrt_object base;
	struct winrt_interface entry;
	HSTRING name, value;
};

static struct pair *pair_of(void *iface) { return (struct pair *)winrt_object_of(iface); }

static void pair_destroy(struct winrt_object *object)
{
	WindowsDeleteString(((struct pair *)object)->name);
	WindowsDeleteString(((struct pair *)object)->value);
}

static HRESULT STDMETHODCALLTYPE pair_name(void *iface, HSTRING *out) { return out ? WindowsDuplicateString(pair_of(iface)->name, out) : E_POINTER; }
static HRESULT STDMETHODCALLTYPE pair_value(void *iface, HSTRING *out) { return out ? WindowsDuplicateString(pair_of(iface)->value, out) : E_POINTER; }

static const __x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderEntryVtbl pair_table = {WINRT_INSPECTABLE, (void *)pair_name, (void *)pair_value};
static const struct winrt_entry pair_entries[] = {
	WINRT_ENTRY(struct pair, entry, IID___x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderEntry), WINRT_END};
static const struct winrt_class pair_kind = {L"Windows.Foundation.WwwFormUrlDecoderEntry", pair_entries, pair_destroy};
static const struct winrt_items_kind pair_list = {&IID___FIVectorView_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry,
	&IID___FIIterable_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry, &IID___FIIterator_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry};

/* Windows.Foundation.WwwFormUrlDecoder: the pairs of a query in order, as a read-only list it answers for itself. */
struct decoder {
	struct winrt_object base;
	struct winrt_interface decoder, view, iterable;
	pairs_class *pairs;
};

static pairs_class *pairs_of(void *iface) { return ((struct decoder *)winrt_object_of(iface))->pairs; }

static void decoder_destroy(struct winrt_object *object)
{
	if (((struct decoder *)object)->pairs)
		((struct decoder *)object)->pairs->lpVtbl->Release(((struct decoder *)object)->pairs);
}

/* The value of the first pair of this name; E_INVALIDARG when none has it. */
static HRESULT STDMETHODCALLTYPE decoder_first_value(void *iface, HSTRING name, HSTRING *out)
{
	pairs_class *pairs = pairs_of(iface);
	UINT32 count = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	pairs->lpVtbl->get_Size(pairs, &count);
	for (UINT32 index = 0; index < count; ++index) {
		pair_class *pair = NULL;
		INT32 order = 1;
		if (FAILED(pairs->lpVtbl->GetAt(pairs, index, &pair)))
			break;
		WindowsCompareStringOrdinal(pair_of(pair)->name, name, &order);
		const HRESULT result = order ? S_FALSE : WindowsDuplicateString(pair_of(pair)->value, out);
		pair->lpVtbl->Release(pair);
		if (result != S_FALSE)
			return result;
	}
	return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE view_at(void *iface, UINT32 index, pair_class **out) { return pairs_of(iface)->lpVtbl->GetAt(pairs_of(iface), index, out); }
static HRESULT STDMETHODCALLTYPE view_size(void *iface, UINT32 *out) { return pairs_of(iface)->lpVtbl->get_Size(pairs_of(iface), out); }

static HRESULT STDMETHODCALLTYPE view_index(void *iface, pair_class *value, UINT32 *index, boolean *found)
{
	return pairs_of(iface)->lpVtbl->IndexOf(pairs_of(iface), value, index, found);
}

static HRESULT STDMETHODCALLTYPE view_many(void *iface, UINT32 start, UINT32 size, pair_class **items, UINT32 *out)
{
	return pairs_of(iface)->lpVtbl->GetMany(pairs_of(iface), start, size, items, out);
}

static HRESULT STDMETHODCALLTYPE decoder_iterate(void *iface, void **out)
{
	__FIIterable_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry *iterable = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = pairs_of(iface)->lpVtbl->QueryInterface(pairs_of(iface), &IID___FIIterable_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry,
		(void **)&iterable);
	if (SUCCEEDED(result)) {
		result = iterable->lpVtbl->First(iterable, (void *)out);
		iterable->lpVtbl->Release(iterable);
	}
	return result;
}

static const __x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderRuntimeClassVtbl decoder_table = {WINRT_INSPECTABLE, (void *)decoder_first_value};
static const __FIVectorView_1_Windows__CFoundation__CIWwwFormUrlDecoderEntryVtbl decoder_view_table = {WINRT_INSPECTABLE, (void *)view_at,
	(void *)view_size, (void *)view_index, (void *)view_many};
static const __FIIterable_1_Windows__CFoundation__CIWwwFormUrlDecoderEntryVtbl decoder_iterable_table = {WINRT_INSPECTABLE, (void *)decoder_iterate};
static const struct winrt_entry decoder_entries[] = {
	WINRT_ENTRY(struct decoder, decoder, IID___x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderRuntimeClass),
	WINRT_ENTRY(struct decoder, view, IID___FIVectorView_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry),
	WINRT_ENTRY(struct decoder, iterable, IID___FIIterable_1_Windows__CFoundation__CIWwwFormUrlDecoderEntry), WINRT_END};
static const struct winrt_class decoder_kind = {L"Windows.Foundation.WwwFormUrlDecoder", decoder_entries, decoder_destroy};

/* The pairs of a query, split at each '&' and at the first '=' of each piece; empty pieces are skipped, and a leading '?' belongs to
 * no name. *out is the decoder's IWwwFormUrlDecoderRuntimeClass. */
HRESULT decoder_create(const WCHAR *query, UINT32 length, void **out)
{
	if (length && query[0] == '?')
		++query, --length;
	UINT32 count = 0;
	IInspectable **items = WINRT_ALLOC(((size_t)length / 2 + 1) * sizeof(*items));
	if (!items)
		return E_OUTOFMEMORY;
	HRESULT result = S_OK;
	for (UINT32 start = 0, end; SUCCEEDED(result) && start < length; start = end + 1) {
		for (end = start; end < length && query[end] != '&'; ++end)
			;
		if (end == start)
			continue;
		UINT32 equals = start;
		while (equals < end && query[equals] != '=')
			++equals;
		struct pair *pair = winrt_new(&pair_kind, sizeof(*pair), NULL);
		if (!pair) {
			result = E_OUTOFMEMORY;
			break;
		}
		pair->entry.table = &pair_table;
		items[count++] = (IInspectable *)&pair->entry;
		result = unescape(query + start, equals - start, &pair->name);
		if (SUCCEEDED(result))
			result = unescape(query + equals + (equals < end), end - equals - (equals < end), &pair->value);
	}
	struct decoder *self = SUCCEEDED(result) ? winrt_new(&decoder_kind, sizeof(*self), NULL) : NULL;
	if (self) {
		self->decoder.table = &decoder_table;
		self->view.table = &decoder_view_table;
		self->iterable.table = &decoder_iterable_table;
		result = winrt_items(&pair_list, items, count, FALSE, (void **)&self->pairs);
		if (SUCCEEDED(result))
			*out = &self->decoder;
		else
			winrt_release(&self->decoder);
	} else if (SUCCEEDED(result))
		result = E_OUTOFMEMORY;
	for (UINT32 index = 0; index < count; ++index)
		winrt_release(items[index]);
	WINRT_FREE(items);
	return result;
}

static HRESULT STDMETHODCALLTYPE decoder_factory_create(void *iface, HSTRING query, void **out)
{
	UINT32 length;
	const WCHAR *characters = winrt_text(query, &length);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return decoder_create(characters, length, out);
}

static const IActivationFactoryVtbl activation_table = {WINRT_INSPECTABLE, (void *)factory_activate};
static const __x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactoryVtbl create_table = {WINRT_INSPECTABLE, (void *)factory_create,
	(void *)factory_relative};
static const __x_ABI_CWindows_CFoundation_CIUriEscapeStaticsVtbl escape_table = {WINRT_INSPECTABLE, (void *)unescape_component,
	(void *)escape_component};
static const struct winrt_entry factory_entries[] = {
	WINRT_ENTRY(struct factory, activation, IID_IActivationFactory),
	WINRT_ENTRY(struct factory, create, IID___x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory),
	WINRT_ENTRY(struct factory, escape, IID___x_ABI_CWindows_CFoundation_CIUriEscapeStatics), WINRT_END};
static const struct winrt_class factory_kind = {L"Windows.Foundation.Uri", factory_entries, NULL};

HRESULT uri_factory(REFIID iid, void **out)
{
	struct factory *self = winrt_new(&factory_kind, sizeof(*self), NULL);
	if (!self)
		return E_OUTOFMEMORY;
	self->activation.table = &activation_table;
	self->create.table = &create_table;
	self->escape.table = &escape_table;
	const HRESULT result = winrt_query(&self->activation, iid, out);
	winrt_release(&self->activation);
	return result;
}

/* The factory of WwwFormUrlDecoder: IActivationFactory (which cannot make one without a query) and IWwwFormUrlDecoderRuntimeClassFactory. */
struct decoder_factory {
	struct winrt_object base;
	struct winrt_interface activation, create;
};

static const __x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderRuntimeClassFactoryVtbl decoder_create_table = {WINRT_INSPECTABLE,
	(void *)decoder_factory_create};
static const struct winrt_entry decoder_factory_entries[] = {
	WINRT_ENTRY(struct decoder_factory, activation, IID_IActivationFactory),
	WINRT_ENTRY(struct decoder_factory, create, IID___x_ABI_CWindows_CFoundation_CIWwwFormUrlDecoderRuntimeClassFactory), WINRT_END};
static const struct winrt_class decoder_factory_kind = {L"Windows.Foundation.WwwFormUrlDecoder", decoder_factory_entries, NULL};

HRESULT decoder_factory(REFIID iid, void **out)
{
	struct decoder_factory *self = winrt_new(&decoder_factory_kind, sizeof(*self), NULL);
	if (!self)
		return E_OUTOFMEMORY;
	self->activation.table = &activation_table;
	self->create.table = &decoder_create_table;
	const HRESULT result = winrt_query(&self->activation, iid, out);
	winrt_release(&self->activation);
	return result;
}
