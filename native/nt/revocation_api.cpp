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
