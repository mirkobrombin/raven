#include "certificates.h"

#include <openssl/x509v3.h>

#include <cstring>

// The revocation lists of crypt32: their contexts, the stores that hold them, and the checks of certificates against them and against
// their issuers.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_invalid_argument = 0x80070057, error_not_found = 0x80092004, error_bad_tag = 0x8009310b,
	error_self_signed = 0x80092007, error_revoked = 0x80092010, error_no_check = 0x80092012, error_offline = 0x80092013;
// CERT_STORE_*_FLAG: what a certificate is checked for, and which lists are wanted.
constexpr uint32_t check_signature = 1, check_time = 2, check_revocation = 4, base_list = 0x100, delta_list = 0x200, no_list = 0x10000, no_issuer = 0x20000;

using ListPointer = std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)>;

ListPointer parse_list(std::span<const uint8_t> bytes)
{
	const unsigned char *at = bytes.data();
	return ListPointer(d2i_X509_CRL(nullptr, &at, long(bytes.size())), X509_CRL_free);
}

std::vector<uint8_t> name_encoding(const X509_NAME *name) { return der_encoding(i2d_X509_NAME, const_cast<X509_NAME *>(name)); }

// A serial number as CRYPT_INTEGER_BLOB holds it: least significant byte first.
std::vector<uint8_t> serial_bytes(const ASN1_INTEGER *serial)
{
	auto bytes = asn1_bytes(serial);
	std::reverse(bytes.begin(), bytes.end());
	return bytes;
}

bool is_delta(const X509_CRL *list) { return X509_CRL_get_ext_by_NID(const_cast<X509_CRL *>(list), NID_delta_crl, -1) >= 0; }

bool signed_by(X509_CRL *list, X509 *issuer)
{
	const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(issuer ? X509_get_pubkey(issuer) : nullptr, EVP_PKEY_free);
	return key && X509_CRL_verify(list, key.get()) == 1;
}

bool in_force(const X509_CRL *list)
{
	const auto now = now_ticks(), next = filetime_of(X509_CRL_get0_nextUpdate(list));
	return now >= filetime_of(X509_CRL_get0_lastUpdate(list)) && (!next || now <= next);
}

const X509_REVOKED *revoked_entry(X509_CRL *list, X509 *certificate)
{
	X509_REVOKED *entry = nullptr;
	return X509_CRL_get0_by_cert(list, &entry, certificate) == 1 ? entry : nullptr;
}

// The bytes of a structure and of what it leads to, for a block of the guest's memory at `base`.
struct GuestImage {
	size_t width;
	uint64_t base;
	std::vector<uint8_t> bytes;

	size_t reserve(size_t size)
	{
		const size_t at = (bytes.size() + 7) / 8 * 8;
		bytes.resize(at + size);
		return at;
	}
	void put32(size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); }
	void put64(size_t at, uint64_t value) { std::memcpy(bytes.data() + at, &value, 8); }
	void put_pointer(size_t at, uint64_t value) { std::memcpy(bytes.data() + at, &value, width); }
	void put_bytes(size_t pointer_at, std::span<const uint8_t> data)
	{
		const size_t at = reserve(data.size());
		std::copy(data.begin(), data.end(), bytes.begin() + ptrdiff_t(at));
		put_pointer(pointer_at, data.empty() ? 0 : base + at);
	}
	void put_blob(size_t start, std::pair<size_t, size_t> blob, std::span<const uint8_t> data)
	{
		put32(start + blob.first, uint32_t(data.size()));
		put_bytes(start + blob.second, data);
	}
	void put_identifier(size_t at, const ASN1_OBJECT *object)
	{
		char text[80] = {};
		OBJ_obj2txt(text, sizeof text, object, 1);
		put_bytes(at, std::span(reinterpret_cast<const uint8_t *>(text), std::strlen(text) + 1));
	}
	// The count of the extensions and the address of their array of CERT_EXTENSION.
	void put_extensions(size_t count_at, size_t array_at, const STACK_OF(X509_EXTENSION) *extensions)
	{
		Layout layout(width);
		const auto name = layout.pointer(), critical = layout.dword();
		const auto value = layout.blob();
		const int count = extensions ? sk_X509_EXTENSION_num(extensions) : 0;
		const size_t array = reserve(size_t(count) * layout.size());
		put32(count_at, uint32_t(count));
		put_pointer(array_at, count ? base + array : 0);
		for (int index = 0; index < count; ++index) {
			auto *extension = sk_X509_EXTENSION_value(extensions, index);
			const size_t at = array + size_t(index) * layout.size();
			put_identifier(at + name, X509_EXTENSION_get_object(extension));
			put32(at + critical, X509_EXTENSION_get_critical(extension) > 0);
			put_blob(at, value, asn1_bytes(X509_EXTENSION_get_data(extension)));
		}
	}
};

// CRL_ENTRY: the serial number, when it was revoked and the entry's extensions.
struct EntryLayout {
	size_t size, date, extension_count, extensions;
	std::pair<size_t, size_t> serial;

	explicit EntryLayout(size_t width)
	{
		Layout entry(width);
		serial = entry.blob();
		date = entry.reserve(8, 4);
		extension_count = entry.dword();
		extensions = entry.pointer();
		size = entry.size();
	}
};

// CRL_INFO.
struct ListLayout {
	size_t size, version, algorithm, this_update, next_update, entry_count, entries, extension_count, extensions;
	std::pair<size_t, size_t> parameters, issuer;

	explicit ListLayout(size_t width)
	{
		Layout info(width);
		version = info.dword();
		algorithm = info.pointer();
		parameters = info.blob();
		issuer = info.blob();
		this_update = info.reserve(8, 4);
		next_update = info.reserve(8, 4);
		entry_count = info.dword();
		entries = info.pointer();
		extension_count = info.dword();
		extensions = info.pointer();
		size = info.size();
	}
};

// CRL_CONTEXT, which lies as CERT_CONTEXT does, its CRL_INFO and everything they point at.
std::vector<uint8_t> list_image(const Encoding &encoded, X509_CRL *list, size_t width, uint64_t base, uint64_t store)
{
	GuestImage image{width, base, {}};
	const ListLayout layout(width);
	const EntryLayout entry(width);
	image.reserve(5 * width);
	const size_t info = image.reserve(layout.size);
	image.put32(0, 0x10001);
	image.put32(2 * width, uint32_t(encoded.size()));
	image.put_bytes(width, encoded);
	image.put_pointer(3 * width, base + info);
	image.put_pointer(4 * width, store);
	const X509_ALGOR *algorithm = nullptr;
	const ASN1_BIT_STRING *signature = nullptr;
	X509_CRL_get0_signature(list, &signature, &algorithm);
	image.put32(info + layout.version, uint32_t(X509_CRL_get_version(list)));
	image.put_identifier(info + layout.algorithm, algorithm->algorithm);
	image.put_blob(info, layout.parameters, algorithm->parameter ? der_encoding(i2d_ASN1_TYPE, algorithm->parameter) : Encoding());
	image.put_blob(info, layout.issuer, name_encoding(X509_CRL_get_issuer(list)));
	image.put64(info + layout.this_update, filetime_of(X509_CRL_get0_lastUpdate(list)));
	image.put64(info + layout.next_update, filetime_of(X509_CRL_get0_nextUpdate(list)));
	const auto *revoked = X509_CRL_get_REVOKED(list);
	const int count = revoked ? sk_X509_REVOKED_num(revoked) : 0;
	const size_t array = image.reserve(size_t(count) * entry.size);
	image.put32(info + layout.entry_count, uint32_t(count));
	image.put_pointer(info + layout.entries, count ? base + array : 0);
	for (int index = 0; index < count; ++index) {
		const auto *item = sk_X509_REVOKED_value(revoked, index);
		const size_t at = array + size_t(index) * entry.size;
		image.put_blob(at, entry.serial, serial_bytes(X509_REVOKED_get0_serialNumber(item)));
		image.put64(at + entry.date, filetime_of(X509_REVOKED_get0_revocationDate(item)));
		image.put_extensions(at + entry.extension_count, at + entry.extensions, X509_REVOKED_get0_extensions(item));
	}
	image.put_extensions(info + layout.extension_count, info + layout.extensions, X509_CRL_get0_extensions(list));
	return std::move(image.bytes);
}

// The contexts of revocation lists programs hold, each with its references: a duplicate is the same context.
struct ListContexts {
	std::mutex lock;
	std::map<uint64_t, uint32_t> references;
	GuestAllocator &allocator;

	explicit ListContexts(GuestAllocator &allocator) : allocator(allocator) {}
	uint64_t create(ApiCall &call, const Encoding &encoded, uint64_t store)
	{
		const auto list = parse_list(encoded);
		if (!list)
			return 0;
		const size_t width = call.pointer_width();
		const auto block = allocator.allocate(list_image(encoded, list.get(), width, 0, store).size(), true);
		if (!block)
			return 0;
		call.write(block, list_image(encoded, list.get(), width, block, store));
		name_context(block, encoded);
		const std::lock_guard guard(lock);
		references[block] = 1;
		return block;
	}
	uint64_t share(uint64_t context)
	{
		const std::lock_guard guard(lock);
		if (const auto held = references.find(context); held != references.end())
			++held->second;
		return context;
	}
	void release(uint64_t context)
	{
		{
			const std::lock_guard guard(lock);
			const auto held = references.find(context);
			if (held == references.end() || --held->second)
				return;
			references.erase(held);
		}
		forget_context(context);
		allocator.release(context);
	}
};

// Whether two lists are the same one at different times: both base or both delta, from one issuer, its key and distribution point alike.
bool same_series(X509_CRL *first, X509_CRL *second)
{
	if (is_delta(first) != is_delta(second) || X509_NAME_cmp(X509_CRL_get_issuer(first), X509_CRL_get_issuer(second)))
		return false;
	for (const int kind : {NID_authority_key_identifier, NID_issuing_distribution_point}) {
		const auto value = [kind](X509_CRL *list) {
			const int at = X509_CRL_get_ext_by_NID(list, kind, -1);
			return at < 0 ? Encoding() : asn1_bytes(X509_EXTENSION_get_data(X509_CRL_get_ext(list, at)));
		};
		if (value(first) != value(second))
			return false;
	}
	return true;
}

uint32_t place_list(CertificateStore &store, const Encoding &encoded, uint32_t disposition, Encoding &kept)
{
	const auto list = parse_list(encoded);
	if (!list)
		return error_bad_tag;
	const uint32_t error = store.read_only ? error_access_denied : place_in_store(store.lists, encoded, disposition, [&](const Encoding &held) {
		const auto other = parse_list(held);
		return other && same_series(list.get(), other.get());
	}, [&](const Encoding &held) {
		return filetime_of(X509_CRL_get0_lastUpdate(list.get())) > filetime_of(X509_CRL_get0_lastUpdate(parse_list(held).get()));
	}, kept);
	if (!error)
		store.changed();
	return error;
}

// Where a walk through the lists of a store goes on after the context it gave last, which it takes back.
size_t after_previous(ApiCall &call, ListContexts &contexts, const std::vector<Encoding> &lists, uint64_t previous)
{
	if (!previous)
		return 0;
	const auto at = find_element(lists, certificate_encoding(call, previous));
	contexts.release(previous);
	return size_t(at - lists.begin()) + (at != lists.end());
}

void register_lists(ApiRegistry &registry, KernelContext &context, const std::shared_ptr<ListContexts> &contexts)
{
	auto &objects = context.objects;
	registry.add("CertCreateCRLContext", 3, [contexts](ApiCall &call) {
		const auto made = call[1] ? contexts->create(call, call.read(call[1], call.u32(2)), 0) : 0;
		if (made)
			call.ret(made);
		else
			call.fail(call[1] ? error_bad_tag : error_invalid_argument, 0);
	});
	registry.add("CertDuplicateCRLContext", 1, [contexts](ApiCall &call) { call.ret(contexts->share(call[0])); });
	registry.add("CertFreeCRLContext", 1, [contexts](ApiCall &call) {
		contexts->release(call[0]);
		call.ret(1);
	});
	const auto add = [&objects, contexts](ApiCall &call, const Encoding &encoded, uint32_t disposition, uint64_t out) {
		const auto store = objects.object_as<CertificateStore>(call[0]);
		Encoding kept;
		if (const uint32_t error = store ? place_list(*store, encoded, disposition, kept) : error_invalid_handle; error) {
			call.fail(error);
			return;
		}
		if (out)
			call.store_pointer(out, contexts->create(call, kept, call[0]));
		call.ret(1);
	};
	registry.add("CertAddEncodedCRLToStore", 6, [add](ApiCall &call) { add(call, call.read(call[2], call.u32(3)), call.u32(4), call[5]); });
	// A link is the element itself, and shares its properties; otherwise the store gets one of its own.
	for (const bool link : {false, true})
		registry.add(link ? "CertAddCRLLinkToStore" : "CertAddCRLContextToStore", 4, [add, link](ApiCall &call) {
			if (!call[1]) {
				call.fail(error_invalid_argument);
				return;
			}
			const auto element = certificate_encoding(call, call[1]);
			add(call, link ? element : element.apart(), call.u32(2), call[3]);
		});
	// The context is released whether or not its store still holds the list.
	registry.add("CertDeleteCRLFromStore", 1, [&objects, contexts](ApiCall &call) {
		if (call[0]) {
			if (const auto store = objects.object_as<CertificateStore>(call.load_pointer(call[0] + 4 * call.pointer_width())))
				store->remove_list(certificate_encoding(call, call[0]));
			contexts->release(call[0]);
		}
		call.ret(1);
	});
	registry.add("CertEnumCRLsInStore", 2, [&objects, contexts](ApiCall &call) {
		const auto store = objects.object_as<CertificateStore>(call[0]);
		const auto lists = store ? store->all_lists() : std::vector<Encoding>();
		const size_t next = after_previous(call, *contexts, lists, call[1]);
		if (next < lists.size())
			call.ret(contexts->create(call, lists[next], call[0]));
		else
			call.fail(store ? error_not_found : error_invalid_handle, 0);
	});
}

void register_list_search(ApiRegistry &registry, KernelContext &context, const std::shared_ptr<ListContexts> &contexts)
{
	auto &objects = context.objects;
	// CertFindCRLInStore(store, encoding, flags, type, parameter, previous): any list, those a certificate's subject issued, those like another
	// one, or those that would name a certificate (CRL_FIND_ISSUED_FOR_PARA: the certificate and its issuer).
	registry.add("CertFindCRLInStore", 6, [&objects, contexts](ApiCall &call) {
		constexpr uint32_t find_any = 0, find_issued_by = 1, find_existing = 2, find_issued_for = 3;
		constexpr uint32_t by_key = 1, by_signature = 2, by_delta = 4, by_base = 8;
		const auto store = objects.object_as<CertificateStore>(call[0]);
		const auto lists = store ? store->all_lists() : std::vector<Encoding>();
		size_t next = after_previous(call, *contexts, lists, call[5]);
		const uint32_t flags = call.u32(2), type = call.u32(3);
		if (!store || type > find_issued_for || (!call[4] && (type == find_existing || type == find_issued_for))) {
			call.fail(store ? error_invalid_argument : error_invalid_handle, 0);
			return;
		}
		const size_t width = call.pointer_width();
		const auto certificate_at = [&call](uint64_t at) { return at ? parse_certificate(certificate_encoding(call, at)) : X509Pointer(nullptr, X509_free); };
		const auto issuer = type == find_issued_by ? certificate_at(call[4]) : type == find_issued_for ? certificate_at(call.load_pointer(call[4] + width)) :
			X509Pointer(nullptr, X509_free);
		const auto subject = type == find_issued_for ? certificate_at(call.load_pointer(call[4])) : X509Pointer(nullptr, X509_free);
		const auto existing = type == find_existing ? parse_list(certificate_encoding(call, call[4])) : ListPointer(nullptr, X509_CRL_free);
		for (; next < lists.size(); ++next) {
			const auto list = parse_list(lists[next]);
			bool match = bool(list);
			if (match && type == find_existing) {
				match = existing && same_series(list.get(), existing.get());
			} else if (match && type != find_any) {
				const auto *name = subject ? X509_get_issuer_name(subject.get()) : issuer ? X509_get_subject_name(issuer.get()) : nullptr;
				const AUTHORITY_KEYID *key = nullptr;
				match = (!name || !X509_NAME_cmp(name, X509_CRL_get_issuer(list.get()))) && (!(flags & by_signature) || signed_by(list.get(), issuer.get())) &&
					(!(flags & (by_delta | by_base)) || (flags & (is_delta(list.get()) ? by_delta : by_base)));
				if (match && (flags & by_key) && issuer) {
					key = static_cast<AUTHORITY_KEYID *>(X509_CRL_get_ext_d2i(list.get(), NID_authority_key_identifier, nullptr, nullptr));
					match = !key || X509_check_akid(issuer.get(), key) == X509_V_OK;
					AUTHORITY_KEYID_free(const_cast<AUTHORITY_KEYID *>(key));
				}
			}
			if (match) {
				call.ret(contexts->create(call, lists[next], call[0]));
				return;
			}
		}
		call.fail(error_not_found, 0);
	});
	// CertGetCRLFromStore(store, issuer, previous, flags): the next list of an issuer, with the checks it failed left in the flags.
	registry.add("CertGetCRLFromStore", 4, [&objects, contexts](ApiCall &call) {
		const auto store = objects.object_as<CertificateStore>(call[0]);
		const auto lists = store ? store->all_lists() : std::vector<Encoding>();
		size_t next = after_previous(call, *contexts, lists, call[2]);
		const uint32_t flags = call[3] ? call.load<uint32_t>(call[3]) : 0;
		if (!store || !call[3] || (flags & ~(check_signature | check_time | base_list | delta_list))) {
			call.fail(store ? error_invalid_argument : error_invalid_handle, 0);
			return;
		}
		const auto issuer = call[1] ? parse_certificate(certificate_encoding(call, call[1])) : X509Pointer(nullptr, X509_free);
		for (; next < lists.size(); ++next) {
			const auto list = parse_list(lists[next]);
			if (!list || (issuer && X509_NAME_cmp(X509_get_subject_name(issuer.get()), X509_CRL_get_issuer(list.get()))) ||
				((flags & (base_list | delta_list)) && !(flags & (is_delta(list.get()) ? delta_list : base_list))))
				continue;
			uint32_t failed = issuer ? 0 : no_issuer;
			if ((flags & check_signature) && !signed_by(list.get(), issuer.get()))
				failed |= check_signature;
			if ((flags & check_time) && !in_force(list.get()))
				failed |= check_time;
			call.store<uint32_t>(call[3], failed);
			call.ret(contexts->create(call, lists[next], call[0]));
			return;
		}
		call.fail(error_not_found, 0);
	});
}

// Whether a list would name a certificate once it is revoked: one for a part of its issuer's certificates says for which.
bool covers(X509_CRL *list, X509 *certificate)
{
	const std::unique_ptr<ISSUING_DIST_POINT, decltype(&ISSUING_DIST_POINT_free)> part(
		static_cast<ISSUING_DIST_POINT *>(X509_CRL_get_ext_d2i(list, NID_issuing_distribution_point, nullptr, nullptr)), ISSUING_DIST_POINT_free);
	if (!part)
		return true;
	const bool authority = X509_check_ca(certificate) != 0;
	if ((part->onlyuser > 0 && authority) || (part->onlyCA > 0 && !authority) || part->onlyattr > 0)
		return false;
	if (!part->distpoint || part->distpoint->type != 0)
		return true;
	const std::unique_ptr<CRL_DIST_POINTS, decltype(&CRL_DIST_POINTS_free)> points(
		static_cast<CRL_DIST_POINTS *>(X509_get_ext_d2i(certificate, NID_crl_distribution_points, nullptr, nullptr)), CRL_DIST_POINTS_free);
	for (int index = 0; points && index < sk_DIST_POINT_num(points.get()); ++index) {
		const auto *place = sk_DIST_POINT_value(points.get(), index)->distpoint;
		if (!place || place->type != 0)
			continue;
		for (int own = 0; own < sk_GENERAL_NAME_num(place->name.fullname); ++own)
			for (int other = 0; other < sk_GENERAL_NAME_num(part->distpoint->name.fullname); ++other)
				if (!GENERAL_NAME_cmp(sk_GENERAL_NAME_value(place->name.fullname, own), sk_GENERAL_NAME_value(part->distpoint->name.fullname, other)))
					return true;
	}
	return false;
}

// The guest's address of the entry of a CRL_INFO for a serial number, or zero.
uint64_t find_entry(ApiCall &call, uint64_t information, std::vector<uint8_t> serial)
{
	const size_t width = call.pointer_width();
	const ListLayout layout(width);
	const EntryLayout entry(width);
	const auto shortest = [](std::vector<uint8_t> number) {
		while (number.size() > 1 && !number.back())
			number.pop_back();
		return number;
	};
	const auto entries = call.load_pointer(information + layout.entries);
	for (uint32_t index = 0, count = call.load<uint32_t>(information + layout.entry_count); index < count; ++index)
		if (shortest(blob_bytes(call, entries + index * entry.size + entry.serial.first)) == shortest(serial))
			return entries + index * entry.size;
	return 0;
}

void register_list_checks(ApiRegistry &registry)
{
	// The information of a context, and the serial number in a CERT_INFO, which follows its version.
	const auto information_of = [](ApiCall &call, uint64_t context) { return call.load_pointer(context + 3 * call.pointer_width()); };
	const auto serial_of = [](ApiCall &call, uint64_t information) { return blob_bytes(call, information + call.pointer_width()); };
	registry.add("CertFindCertificateInCRL", 5, [information_of, serial_of](ApiCall &call) {
		call.store_pointer(call[4], find_entry(call, information_of(call, call[1]), serial_of(call, information_of(call, call[0]))));
		call.ret(1);
	});
	// CertVerifyCRLRevocation(encoding, certificate information, count, lists): whether none of the CRL_INFOs names the certificate.
	registry.add("CertVerifyCRLRevocation", 4, [serial_of](ApiCall &call) {
		const auto serial = serial_of(call, call[1]);
		for (uint32_t index = 0; index < call.u32(2); ++index)
			if (find_entry(call, call.load_pointer(call[3] + index * call.pointer_width()), serial)) {
				call.fail(error_revoked);
				return;
			}
		call.ret(1);
	});
	registry.add("CertVerifyCRLTimeValidity", 2, [](ApiCall &call) {
		const ListLayout layout(call.pointer_width());
		const uint64_t at = call[0] ? call.load<uint64_t>(call[0]) : now_ticks(), next = call.load<uint64_t>(call[1] + layout.next_update);
		call.ret(at < call.load<uint64_t>(call[1] + layout.this_update) ? uint64_t(-1) : next && at > next ? 1 : 0);
	});
	registry.add("CertIsValidCRLForCertificate", 4, [](ApiCall &call) {
		const auto certificate = call[0] ? parse_certificate(certificate_encoding(call, call[0])) : X509Pointer(nullptr, X509_free);
		const auto list = call[1] ? parse_list(certificate_encoding(call, call[1])) : ListPointer(nullptr, X509_CRL_free);
		call.ret(certificate && list && covers(list.get(), certificate.get()));
	});
	// A list keeps its properties in the same way as a certificate.
	for (const auto &[name, model, count] : {std::tuple<const char *, const char *, uint32_t>{"CertGetCRLContextProperty", "CertGetCertificateContextProperty", 4},
			{"CertSetCRLContextProperty", "CertSetCertificateContextProperty", 4}, {"CertEnumCRLContextProperties", "CertEnumCertificateContextProperties", 2}})
		if (const auto found = registry.find(model))
			registry.add(name, count, found->second);
}

// What is left of the checks CERT_STORE_*_FLAG asks of a certificate after those it passes, with the lists of its issuer's store.
uint32_t failed_checks(X509 *subject, X509 *issuer, const std::vector<Encoding> &lists, uint32_t flags)
{
	const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(X509_get_pubkey(issuer), EVP_PKEY_free);
	if ((flags & check_signature) && key && X509_verify(subject, key.get()) == 1)
		flags &= ~check_signature;
	const auto now = now_ticks();
	if ((flags & check_time) && now >= filetime_of(X509_get0_notBefore(subject)) && now <= filetime_of(X509_get0_notAfter(subject)))
		flags &= ~check_time;
	if (flags & check_revocation) {
		bool found = false, revoked = false;
		for (const auto &encoded : lists)
			if (const auto list = parse_list(encoded); list && !X509_NAME_cmp(X509_get_subject_name(issuer), X509_CRL_get_issuer(list.get())) && signed_by(list.get(), issuer)) {
				found = true;
				revoked = revoked || revoked_entry(list.get(), subject);
			}
		if (!found)
			flags |= no_list;
		if (!revoked)
			flags &= ~check_revocation;
	}
	return flags;
}

void register_issuer_checks(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	const auto lists_of = [&objects](ApiCall &call, uint64_t certificate) {
		const auto store = objects.object_as<CertificateStore>(call.load_pointer(certificate + 4 * call.pointer_width()));
		return store ? store->all_lists() : std::vector<Encoding>();
	};
	constexpr uint32_t known = check_signature | check_time | check_revocation;
	registry.add("CertVerifySubjectCertificateContext", 3, [lists_of](ApiCall &call) {
		const uint32_t flags = call.load<uint32_t>(call[2]);
		if (!call[0] || (flags & ~(known | no_list | no_issuer))) {
			call.fail(error_invalid_argument);
			return;
		}
		const auto subject = parse_certificate(certificate_encoding(call, call[0]));
		const bool own = subject && !X509_NAME_cmp(X509_get_subject_name(subject.get()), X509_get_issuer_name(subject.get()));
		const uint64_t from = call[1] ? call[1] : own ? call[0] : 0;
		const auto issuer = from ? parse_certificate(certificate_encoding(call, from)) : X509Pointer(nullptr, X509_free);
		call.store<uint32_t>(call[2], subject && issuer ? failed_checks(subject.get(), issuer.get(), lists_of(call, from), flags) : flags | no_issuer);
		call.ret(1);
	});
	// CertGetIssuerCertificateFromStore(store, subject, previous, flags): the next certificate that may have issued the subject, with the checks
	// that failed left in the flags; a self-signed one has no other issuer.
	registry.add("CertGetIssuerCertificateFromStore", 4, [lists_of, &registry](ApiCall &call) {
		const uint32_t flags = call[3] ? call.load<uint32_t>(call[3]) : ~0U;
		const auto subject = call[1] ? parse_certificate(certificate_encoding(call, call[1])) : X509Pointer(nullptr, X509_free);
		if (!subject || (flags & ~known)) {
			if (call[2])
				serve(registry, call, "CertFreeCertificateContext", {call[2]});
			call.fail(error_invalid_argument, 0);
			return;
		}
		if (!X509_NAME_cmp(X509_get_subject_name(subject.get()), X509_get_issuer_name(subject.get()))) {
			if (call[2])
				serve(registry, call, "CertFreeCertificateContext", {call[2]});
			call.store<uint32_t>(call[3], failed_checks(subject.get(), subject.get(), lists_of(call, call[1]), flags));
			call.fail(error_self_signed, 0);
			return;
		}
		for (uint64_t at = call[2]; (at = serve(registry, call, "CertEnumCertificatesInStore", {call[0], at}));) {
			const auto issuer = parse_certificate(certificate_encoding(call, at));
			if (issuer && !X509_NAME_cmp(X509_get_subject_name(issuer.get()), X509_get_issuer_name(subject.get()))) {
				call.store<uint32_t>(call[3], failed_checks(subject.get(), issuer.get(), lists_of(call, at), flags));
				call.ret(at);
				return;
			}
		}
		call.fail(error_not_found, 0);
	});
	// CertVerifyRevocation(encoding, type, count, contexts, flags, parameters, status): a chain of certificates against the lists in the stores
	// of the program and of the certificates. Nothing is fetched, so a certificate without a list there cannot be told.
	registry.add("CertVerifyRevocation", 7, [&objects, lists_of](ApiCall &call) {
		const size_t width = call.pointer_width();
		Layout layout(width);
		layout.dword();
		const auto issuer_at = layout.pointer(), count_at = layout.dword(), stores_at = layout.pointer(), list_store_at = layout.pointer();
		const auto finish = [&call](uint32_t index, uint32_t error, uint32_t reason) {
			if (call[6] && call.load<uint32_t>(call[6]) >= 16) {
				call.store<uint32_t>(call[6] + 4, index);
				call.store<uint32_t>(call[6] + 8, error);
				call.store<uint32_t>(call[6] + 12, reason);
			}
			if (error)
				call.fail(error);
			else
				call.ret(1);
		};
		const uint32_t count = call.u32(2);
		if (call.u32(1) != 1 || !count || !call[3]) {
			finish(0, call.u32(1) != 1 ? error_no_check : error_invalid_argument, 0);
			return;
		}
		std::vector<Encoding> given;
		const auto take = [&](uint64_t handle) {
			if (const auto store = objects.object_as<CertificateStore>(handle))
				for (auto &list : store->all_lists())
					given.push_back(std::move(list));
		};
		if (call[5] && call.load<uint32_t>(call[5]) >= layout.size()) {
			for (uint32_t index = 0; index < call.load<uint32_t>(call[5] + count_at); ++index)
				take(call.load_pointer(call.load_pointer(call[5] + stores_at) + index * width));
			take(call.load_pointer(call[5] + list_store_at));
		}
		for (uint32_t index = 0; index < count; ++index) {
			const auto at = call.load_pointer(call[3] + index * width);
			const auto subject = parse_certificate(certificate_encoding(call, at));
			const uint64_t next = index + 1 < count ? call.load_pointer(call[3] + (index + 1) * width) : call[5] ? call.load_pointer(call[5] + issuer_at) : 0;
			const bool own = subject && !X509_NAME_cmp(X509_get_subject_name(subject.get()), X509_get_issuer_name(subject.get()));
			const auto issuer = own || next ? parse_certificate(certificate_encoding(call, own ? at : next)) : X509Pointer(nullptr, X509_free);
			auto lists = given;
			for (auto &list : lists_of(call, at))
				lists.push_back(std::move(list));
			bool found = false, current = false;
			for (const auto &encoded : lists) {
				const auto list = parse_list(encoded);
				if (!subject || !issuer || !list || X509_NAME_cmp(X509_get_issuer_name(subject.get()), X509_CRL_get_issuer(list.get())) || !signed_by(list.get(), issuer.get()) ||
					!covers(list.get(), subject.get()))
					continue;
				if (const auto *entry = revoked_entry(list.get(), subject.get())) {
					const std::unique_ptr<ASN1_ENUMERATED, decltype(&ASN1_ENUMERATED_free)> reason(
						static_cast<ASN1_ENUMERATED *>(X509_REVOKED_get_ext_d2i(entry, NID_crl_reason, nullptr, nullptr)), ASN1_ENUMERATED_free);
					finish(index, error_revoked, reason ? uint32_t(ASN1_ENUMERATED_get(reason.get())) : 0);
					return;
				}
				found = true;
				current = current || in_force(list.get());
			}
			if (!current) {
				finish(index, found ? error_offline : error_no_check, 0);
				return;
			}
		}
		finish(0, 0, 0);
	});
}

}

void register_revocation_api(ApiRegistry &registry, KernelContext &context)
{
	const auto contexts = std::make_shared<ListContexts>(context.allocator);
	register_lists(registry, context, contexts);
	register_list_search(registry, context, contexts);
	register_list_checks(registry);
	register_issuer_checks(registry, context);
}

}
