#include "certificates.h"
#include "text.h"

#include <openssl/pem.h>
#include <openssl/pkcs7.h>

#include <cstring>
#include <set>

// The written forms of crypt32's certificate stores: the serialized store, with the properties of its elements, and the PKCS #7 message
// that only carries certificates and revocation lists; in the program's memory and in files.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_invalid_handle = 6, error_file_exists = 80, error_invalid_parameter = 87, error_invalid_argument = 0x80070057,
	error_not_found = 0x80092004, error_no_match = 0x80092009;
constexpr uint32_t as_store = 1, as_message = 2;
constexpr uint32_t certificate_element = 32, list_element = 33, trust_element = 34, store_magic = 0x54524543;
constexpr uint32_t property_key_provider = 2, property_store_name = 0x1000, property_access = 14;
// Handles, which mean nothing outside the process, and the use of the key, which its provider tells.
const std::set<uint32_t> transient_properties{1, 5, 6, 78, 79, 99, 100};

void put32(std::vector<uint8_t> &bytes, uint32_t value)
{
	for (int shift = 0; shift < 32; shift += 8)
		bytes.push_back(uint8_t(value >> shift));
}

uint32_t get32(std::span<const uint8_t> bytes, size_t at)
{
	uint32_t value = 0;
	std::memcpy(&value, bytes.data() + at, 4);
	return value;
}

void put_element(std::vector<uint8_t> &bytes, uint32_t kind, std::span<const uint8_t> value)
{
	for (const uint32_t word : {kind, 1U, uint32_t(value.size())})
		put32(bytes, word);
	bytes.insert(bytes.end(), value.begin(), value.end());
}

// The provider of a private key as stores keep it: seven numbers, with the places of the two names from the start, and the names.
std::vector<uint8_t> written_provider(const std::vector<uint8_t> &packed)
{
	const auto provider = KeyProvider::unpacked(packed);
	if (!provider)
		return {};
	std::vector<uint8_t> bytes;
	const uint32_t names = 28, second = names + uint32_t(provider->container.size() + 1) * 2;
	for (const uint32_t word : {names, second, provider->type, provider->flags, 0U, 0U, provider->use})
		put32(bytes, word);
	for (const auto *name : {&provider->container, &provider->provider})
		for (const char16_t character : *name + u'\0') {
			bytes.push_back(uint8_t(character));
			bytes.push_back(uint8_t(character >> 8));
		}
	return bytes;
}

std::vector<uint8_t> read_provider(std::span<const uint8_t> bytes)
{
	if (bytes.size() < 28)
		return {};
	const auto name = [&](size_t at) {
		std::u16string text;
		for (; at + 1 < bytes.size() && (bytes[at] || bytes[at + 1]); at += 2)
			text.push_back(char16_t(bytes[at] | bytes[at + 1] << 8));
		return text;
	};
	return KeyProvider{name(get32(bytes, 0)), name(get32(bytes, 4)), get32(bytes, 8), get32(bytes, 12), get32(bytes, 24)}.packed();
}

}

std::vector<uint8_t> written_element(uint32_t kind, const Encoding &encoded)
{
	std::vector<uint8_t> bytes;
	auto &properties = certificate_properties();
	const std::lock_guard guard(properties.lock);
	if (const auto known = properties.values.find(encoded); known != properties.values.end())
		for (const auto &[property, value] : known->second)
			if (!transient_properties.contains(property))
				put_element(bytes, property, property == property_key_provider ? written_provider(value) : value);
	put_element(bytes, kind, encoded);
	return bytes;
}

std::optional<std::vector<StoreElement>> read_elements(std::span<const uint8_t> bytes)
{
	std::vector<StoreElement> elements;
	StoreElement next{};
	while (bytes.size() >= 12) {
		const uint32_t kind = get32(bytes, 0), length = get32(bytes, 8);
		if (!kind)
			return elements;
		if (length > bytes.size() - 12)
			return std::nullopt;
		const auto value = bytes.subspan(12, length);
		if (kind >= certificate_element && kind <= trust_element) {
			next.kind = kind;
			next.encoded.assign(value.begin(), value.end());
			elements.push_back(std::move(next));
			next = {};
		} else {
			next.properties[kind] = kind == property_key_provider ? read_provider(value) : std::vector<uint8_t>(value.begin(), value.end());
		}
		bytes = bytes.subspan(12 + length);
	}
	return bytes.empty() ? std::optional(elements) : std::nullopt;
}

void keep_properties(const StoreElement &element)
{
	auto &properties = certificate_properties();
	const std::lock_guard guard(properties.lock);
	for (const auto &[property, value] : element.properties)
		properties.values[element.encoded][property] = value;
}

namespace {

bool is_list(std::span<const uint8_t> encoded)
{
	const unsigned char *at = encoded.data();
	return std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)>(d2i_X509_CRL(nullptr, &at, long(encoded.size())), X509_CRL_free) != nullptr;
}

using MessagePointer = std::unique_ptr<PKCS7, decltype(&PKCS7_free)>;

std::vector<uint8_t> written_message(const CertificateStore &store)
{
	const MessagePointer message(PKCS7_new(), PKCS7_free);
	if (!message || !PKCS7_set_type(message.get(), NID_pkcs7_signed) || !PKCS7_content_new(message.get(), NID_pkcs7_data) || PKCS7_set_detached(message.get(), 1) < 0)
		return {};
	for (const auto &encoded : store.all())
		if (const auto certificate = parse_certificate(encoded))
			PKCS7_add_certificate(message.get(), certificate.get());
	for (const auto &encoded : store.all_lists()) {
		const unsigned char *at = encoded.data();
		if (const std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)> list(d2i_X509_CRL(nullptr, &at, long(encoded.size())), X509_CRL_free); list)
			PKCS7_add_crl(message.get(), list.get());
	}
	return der_encoding(i2d_PKCS7, message.get());
}

std::vector<uint8_t> written_store(const CertificateStore &store, uint32_t form)
{
	if (form == as_message)
		return written_message(store);
	std::vector<uint8_t> bytes;
	put32(bytes, 0);
	put32(bytes, store_magic);
	const auto add = [&bytes](uint32_t kind, const std::vector<Encoding> &held) {
		for (const auto &encoded : held) {
			const auto element = written_element(kind, encoded);
			bytes.insert(bytes.end(), element.begin(), element.end());
		}
	};
	add(certificate_element, store.all());
	add(list_element, store.all_lists());
	bytes.resize(bytes.size() + 12);
	return bytes;
}

bool read_serialized(CertificateStore &store, std::span<const uint8_t> bytes)
{
	const auto elements = bytes.size() >= 8 && !get32(bytes, 0) && get32(bytes, 4) == store_magic ? read_elements(bytes.subspan(8)) : std::nullopt;
	for (const auto &element : elements.value_or(std::vector<StoreElement>())) {
		if (element.kind == certificate_element && parse_certificate(element.encoded))
			store.certificates.push_back(element.encoded);
		else if (element.kind == list_element && is_list(element.encoded))
			store.lists.push_back(element.encoded);
		else
			continue;
		keep_properties(element);
	}
	return elements.has_value();
}

bool read_message(CertificateStore &store, std::span<const uint8_t> bytes)
{
	const unsigned char *at = bytes.data();
	const MessagePointer message(d2i_PKCS7(nullptr, &at, long(bytes.size())), PKCS7_free);
	if (!message || !PKCS7_type_is_signed(message.get()) || !message->d.sign)
		return false;
	for (int index = 0; index < sk_X509_num(message->d.sign->cert); ++index)
		store.certificates.push_back(der_encoding(i2d_X509, sk_X509_value(message->d.sign->cert, index)));
	for (int index = 0; index < sk_X509_CRL_num(message->d.sign->crl); ++index)
		store.lists.push_back(der_encoding(i2d_X509_CRL, sk_X509_CRL_value(message->d.sign->crl, index)));
	return true;
}

// One DER encoding: a certificate, a revocation list or a message that carries them.
bool read_encoding(CertificateStore &store, std::span<const uint8_t> bytes, uint32_t &form)
{
	if (parse_certificate(bytes)) {
		store.certificates.emplace_back(bytes.begin(), bytes.end());
	} else if (is_list(bytes)) {
		store.lists.emplace_back(bytes.begin(), bytes.end());
	} else {
		form = as_message;
		return read_message(store, bytes);
	}
	return true;
}

// Whatever a certificate file holds: a serialized store, an encoding, or encodings in base64 with or without their headings.
bool read_any(CertificateStore &store, std::span<const uint8_t> bytes, uint32_t &form)
{
	if (read_serialized(store, bytes) || (!bytes.empty() && bytes[0] == 0x30 && read_encoding(store, bytes, form)))
		return true;
	const std::unique_ptr<BIO, decltype(&BIO_free)> text(BIO_new_mem_buf(bytes.data(), int(bytes.size())), BIO_free);
	bool found = false;
	char *name = nullptr, *header = nullptr;
	unsigned char *data = nullptr;
	long length = 0;
	while (text && PEM_read_bio(text.get(), &name, &header, &data, &length)) {
		found = read_encoding(store, std::span(data, size_t(length)), form) || found;
		OPENSSL_free(name);
		OPENSSL_free(header);
		OPENSSL_free(data);
	}
	if (found)
		return true;
	std::vector<uint8_t> letters;
	std::copy_if(bytes.begin(), bytes.end(), std::back_inserter(letters), [](uint8_t character) { return character > ' '; });
	std::vector<uint8_t> decoded(letters.size() / 4 * 3 + 3);
	const int size = letters.empty() || letters.size() % 4 ? -1 : EVP_DecodeBlock(decoded.data(), letters.data(), int(letters.size()));
	if (size <= 0)
		return false;
	decoded.resize(size_t(size));
	return read_encoding(store, decoded, form);
}

// Files are reached through the program's own calls, so its drives, layers and permissions hold for them.
class ProgramFile {
public:
	ProgramFile(const ApiRegistry &registry, ApiCall &call, uint64_t handle) : registry(registry), call(call), handle(handle) {}
	ProgramFile(const ApiRegistry &registry, ApiCall &call, const std::u16string &path, uint32_t access, uint32_t disposition) : registry(registry), call(call), owned(true)
	{
		std::vector<uint8_t> name((path.size() + 1) * 2);
		std::memcpy(name.data(), path.data(), path.size() * 2);
		constexpr uint32_t share_read = 1, normal = 0x80;
		handle = serve(registry, call, "CreateFileW", {call.lend(std::move(name)), access, share_read, 0, disposition, normal, 0});
	}
	ProgramFile(const ProgramFile &) = delete;
	~ProgramFile()
	{
		if (owned && opened())
			serve(registry, call, "CloseHandle", {handle});
	}
	bool opened() const { return handle && uint32_t(handle) != ~0U; }
	std::vector<uint8_t> read()
	{
		const uint32_t size = uint32_t(serve(registry, call, "GetFileSize", {handle, 0}));
		if (!size || size == ~0U || size > 64U << 20)
			return {};
		const auto room = call.lend(std::vector<uint8_t>(size)), taken = call.lend(std::vector<uint8_t>(4));
		if (!serve(registry, call, "ReadFile", {handle, room, size, taken, 0}))
			return {};
		return call.read(room, call.load<uint32_t>(taken));
	}
	bool write(const std::vector<uint8_t> &bytes)
	{
		return uint32_t(serve(registry, call, "WriteFile", {handle, call.lend(bytes), bytes.size(), call.lend(std::vector<uint8_t>(4)), 0})) != 0;
	}

private:
	const ApiRegistry &registry;
	ApiCall &call;
	uint64_t handle = 0;
	bool owned = false;
};

constexpr uint32_t generic_read = 0x80000000, generic_write = 0x40000000, create_always = 2, open_existing = 3;
