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

constexpr uint32_t error_file_not_found = 2, error_invalid_handle = 6, error_file_exists = 80, error_invalid_argument = 0x80070057,
	error_not_found = 0x80092004, error_no_match = 0x80092009;
constexpr uint32_t as_store = 1, as_message = 2;
constexpr uint32_t store_magic = 0x54524543;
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

void put_element(std::vector<uint8_t> &bytes, uint32_t kind, uint32_t encoding, std::span<const uint8_t> value)
{
	for (const uint32_t word : {kind, encoding, uint32_t(value.size())})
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
	// How the element is encoded, as its context tells it: a trust list is a message too.
	const uint32_t encoding = kind == trust_element ? 0x10001 : 1;
	std::vector<uint8_t> bytes;
	for (const auto &[property, value] : encoded.properties())
		if (!transient_properties.contains(property))
			put_element(bytes, property, encoding, property == property_key_provider ? written_provider(value) : value);
	put_element(bytes, kind, encoding, encoded);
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
			next.encoded.give(kind, kind == property_key_provider ? read_provider(value) : std::vector<uint8_t>(value.begin(), value.end()));
		}
		bytes = bytes.subspan(12 + length);
	}
	return bytes.empty() ? std::optional(elements) : std::nullopt;
}

namespace {

bool is_list(std::span<const uint8_t> encoded)
{
	const unsigned char *at = encoded.data();
	return std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)>(d2i_X509_CRL(nullptr, &at, long(encoded.size())), X509_CRL_free) != nullptr;
}

using MessagePointer = std::unique_ptr<PKCS7, decltype(&PKCS7_free)>;

// The message without content or signers that only carries what a store holds. It is written here because the order of the store is kept,
// where the rules for a set would have its revocation lists sorted.
std::vector<uint8_t> written_message(const CertificateStore &store)
{
	const auto joined = [](const std::vector<Encoding> &held) {
		std::vector<uint8_t> bytes;
		for (const auto &encoded : held)
			bytes.insert(bytes.end(), encoded.begin(), encoded.end());
		return bytes;
	};
	const auto certificates = joined(store.all()), lists = joined(store.all_lists());
	const std::vector<std::vector<uint8_t>> parts{{0x02, 0x01, 0x01}, {0x31, 0x00}, der_value(0x30, der_identifier("1.2.840.113549.1.7.1")),
		certificates.empty() ? certificates : der_value(0xa0, certificates), lists.empty() ? lists : der_value(0xa1, lists), {0x31, 0x00}};
	std::vector<uint8_t> content;
	for (const auto &part : parts)
		content.insert(content.end(), part.begin(), part.end());
	auto message = der_identifier("1.2.840.113549.1.7.2");
	const auto wrapped = der_value(0xa0, der_value(0x30, content));
	message.insert(message.end(), wrapped.begin(), wrapped.end());
	return der_value(0x30, message);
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
	add(trust_element, store.all_trust_lists());
	bytes.resize(bytes.size() + 12);
	return bytes;
}

bool read_serialized(CertificateStore &store, std::span<const uint8_t> bytes)
{
	const auto elements = bytes.size() >= 8 && !get32(bytes, 0) && get32(bytes, 4) == store_magic ? read_elements(bytes.subspan(8)) : std::nullopt;
	for (const auto &element : elements.value_or(std::vector<StoreElement>())) {
		if (element.kind == certificate_element && parse_certificate(element.encoded))
			hold_element(store.certificates, element.encoded);
		else if (element.kind == list_element && is_list(element.encoded))
			hold_element(store.lists, element.encoded);
		else if (element.kind == trust_element && trust_list_in(element.encoded))
			hold_element(store.trust_lists, element.encoded);
	}
	return elements.has_value();
}

bool read_message(CertificateStore &store, std::span<const uint8_t> bytes)
{
	const unsigned char *at = bytes.data();
	const MessagePointer message(d2i_PKCS7(nullptr, &at, long(bytes.size())), PKCS7_free);
	if (!message || !PKCS7_type_is_signed(message.get()) || !message->d.sign)
		return false;
	if (trust_list_in(bytes))
		hold_element(store.trust_lists, std::vector<uint8_t>(bytes.begin(), bytes.end()));
	for (int index = 0; index < sk_X509_num(message->d.sign->cert); ++index)
		hold_element(store.certificates, der_encoding(i2d_X509, sk_X509_value(message->d.sign->cert, index)));
	for (int index = 0; index < sk_X509_CRL_num(message->d.sign->crl); ++index)
		hold_element(store.lists, der_encoding(i2d_X509_CRL, sk_X509_CRL_value(message->d.sign->crl, index)));
	return true;
}

// One DER encoding: a certificate, a revocation list or a message that carries them, or is a trust list itself.
bool read_encoding(CertificateStore &store, std::span<const uint8_t> bytes, uint32_t &form)
{
	if (parse_certificate(bytes)) {
		hold_element(store.certificates, std::vector<uint8_t>(bytes.begin(), bytes.end()));
	} else if (is_list(bytes)) {
		hold_element(store.lists, std::vector<uint8_t>(bytes.begin(), bytes.end()));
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

// Writes a store that commits its changes back to its file, when it has any.
bool commit(const ApiRegistry &registry, ApiCall &call, CertificateStore &store, bool forced)
{
	auto bytes = written_store(store, store.file_form);
	if (store.file.empty() || (!forced && bytes == store.written))
		return true;
	ProgramFile file(registry, call, store.file, generic_write, create_always);
	if (!file.opened() || !file.write(bytes))
		return false;
	store.written = std::move(bytes);
	return true;
}

std::u16string narrow_path(ApiCall &call, uint64_t address) { return from_ansi(call.narrow(address), system_ansi_page()); }

// The number of a store provider named by its text, zero for none.
uint32_t provider_number(std::string name)
{
	std::transform(name.begin(), name.end(), name.begin(), [](char character) { return character >= 'A' && character <= 'Z' ? char(character + 32) : character; });
	for (const auto &[text, number] : {std::pair<std::string_view, uint32_t>{"memory", 2}, {"file", 8}, {"system", 10}, {"pkcs7", 5}, {"serialized", 6}, {"collection", 11},
			{"systemregistry", 13}, {"physical", 14}})
		if (name == text)
			return number;
	return 0;
}

void register_opening(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	// CertOpenStore(provider, encoding, cryptographic provider, flags, parameter): the providers that read a store from somewhere.
	registry.wrap("CertOpenStore", 5, [&objects, &registry](ApiCall &call, const ApiHandler &previous) {
		constexpr uint32_t file_provider = 3, registry_provider = 4, collection = 11, message_provider = 5, serialized_provider = 6, path_provider_a = 7, path_provider_w = 8, system_a = 9, system_w = 10,
			system_registry_a = 12, system_registry_w = 13, physical = 14;
		constexpr uint32_t read_only = 0x8000, existing_only = 0x4000, new_only = 0x2000, delete_store = 0x10, commits = 0x10000, relocated = 0x80000000;
		const uint32_t provider = call[0] > 0xffff ? provider_number(call.narrow(call[0], 64)) : uint32_t(call[0]), flags = call.u32(3);
		auto store = std::make_shared<CertificateStore>();
		uint32_t error = call[4] ? 0 : error_invalid_argument, form = as_store;
		if (provider == file_provider && call[4]) {
			const auto bytes = ProgramFile(registry, call, call[4]).read();
			error = bytes.empty() || read_any(*store, bytes, form) ? 0 : error_no_match;
		} else if ((provider == message_provider || provider == serialized_provider) && call[4]) {
			const auto bytes = blob_bytes(call, call[4]);
			error = (provider == message_provider ? read_message(*store, bytes) : read_serialized(*store, bytes)) ? 0 : error_no_match;
		} else if ((provider == path_provider_a || provider == path_provider_w) && call[4]) {
			const auto path = provider == path_provider_a ? narrow_path(call, call[4]) : call.wide(call[4]);
			ProgramFile file(registry, call, path, generic_read, open_existing);
			const auto bytes = file.opened() ? file.read() : std::vector<uint8_t>();
			if (file.opened() ? (flags & new_only) != 0 : (flags & (existing_only | read_only)) != 0)
				error = file.opened() ? error_file_exists : error_file_not_found;
			else if (!bytes.empty() && !read_any(*store, bytes, form))
				error = error_no_match;
			if (!error && (flags & commits) && !(flags & read_only)) {
				store->file = path;
				store->file_form = form;
				store->written = bytes;
			}
		} else if ((provider == system_a || provider == system_w || provider == system_registry_a || provider == system_registry_w || provider == physical) && call[4]) {
			// "computer\store" and, for a physical store, "store\part"; CERT_SYSTEM_STORE_RELOCATE_PARA puts the name behind a key.
			const uint64_t at = flags & relocated ? call.load_pointer(call[4] + call.pointer_width()) : call[4];
			auto name = provider == system_a || provider == system_registry_a ? narrow_path(call, at) : call.wide(at);
			while (name.starts_with(u'\\'))
				name.erase(0, 1);
			if (provider == physical && name.rfind(u'\\') != name.npos)
				name.erase(name.rfind(u'\\'));
			if (name.rfind(u'\\') != name.npos)
				name.erase(0, name.rfind(u'\\') + 1);
			std::vector<uint8_t> text((name.size() + 1) * 2);
			std::memcpy(text.data(), name.data(), name.size() * 2);
			auto inner = call.with({system_w, call[1], call[2], call[3], call.lend(std::move(text))});
			previous(inner);
			call.ret(inner.result);
			return;
		} else if (provider < file_provider || provider > physical || provider == registry_provider || provider == collection) {
			auto inner = call.with({provider, call[1], call[2], call[3], call[4]});
			previous(inner);
			call.ret(inner.result);
			return;
		}
		if (flags & delete_store) {
			call.fail(error_invalid_argument, 0);
			return;
		}
		const auto made = error ? decltype(objects.add_object(store)){} : objects.add_object(store);
		if (error || made.status)
			call.fail(error ? error : 8, 0);
		else
			call.ret(made.value);
	});
	if (const auto found = registry.find("CertOpenStore"))
		registry.add("RavenOpenStore", 5, found->second);
	registry.wrap("CertCloseStore", 2, [&objects, &registry](ApiCall &call, const ApiHandler &previous) {
		if (const auto store = objects.object_as<CertificateStore>(call[0]))
			commit(registry, call, *store, false);
		previous(call);
	});
	registry.wrap("CertControlStore", 4, [&objects, &registry](ApiCall &call, const ApiHandler &previous) {
		constexpr uint32_t control_resync = 1, control_commit = 3, forced = 1, cleared = 2;
		const auto store = objects.object_as<CertificateStore>(call[0]);
		if (store && call.u32(2) == control_resync && store->reread)
			store->reread(*store);
		if (store && call.u32(2) == control_commit && (call.u32(1) & cleared))
			store->file.clear();
		else if (store && call.u32(2) == control_commit && !commit(registry, call, *store, call.u32(1) & forced)) {
			call.fail(5);
			return;
		}
		previous(call);
	});
}

void register_saving(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	// CertSaveStore(store, encoding, form, place, parameter, flags): in an open file, a CRYPT_DATA_BLOB or a file of that name.
	registry.add("CertSaveStore", 6, [&objects, &registry](ApiCall &call) {
		constexpr uint32_t to_file = 1, to_memory = 2, to_path_a = 3, to_path_w = 4;
		const auto store = objects.object_as<CertificateStore>(call[0]);
		const uint32_t form = call.u32(2), place = call.u32(3);
		if (!store || !call[4] || (form != as_store && form != as_message) || !place || place > to_path_w) {
			call.fail(store ? error_invalid_argument : error_invalid_handle);
			return;
		}
		const auto bytes = written_store(*store, form);
		if (place == to_memory) {
			const auto buffer = call.load_pointer(call[4] + call.pointer_width());
			answer_sized(call, buffer, call[4], bytes);
			return;
		}
		bool written = false;
		if (place == to_file)
			written = ProgramFile(registry, call, call[4]).write(bytes);
		else if (ProgramFile file(registry, call, place == to_path_a ? narrow_path(call, call[4]) : call.wide(call[4]), generic_write, create_always); file.opened())
			written = file.write(bytes);
		// Otherwise the call that failed has left its error.
		call.ret(written);
	});
	for (const auto &[name, kind] : {std::pair<const char *, uint32_t>{"CertSerializeCertificateStoreElement", certificate_element}, {"CertSerializeCRLStoreElement", list_element},
			{"CertSerializeCTLStoreElement", trust_element}})
		registry.add(name, 4, [kind](ApiCall &call) {
			if (!call[0] || !call[3]) {
				call.fail(error_invalid_argument);
				return;
			}
			answer_sized(call, call[2], call[3], written_element(kind, certificate_encoding(call, call[0])));
		});
	// CertAddSerializedElementToStore(store, element, size, disposition, flags, kinds, kind, context): without a store it only makes the
	// context. The kinds are a mask of 1 << CERT_STORE_*_CONTEXT, and the kind one of them.
	registry.add("CertAddSerializedElementToStore", 8, [&registry](ApiCall &call) {
		struct Calls {
			const char *create, *add, *free;
		};
		static constexpr Calls calls[] = {{"CertCreateCertificateContext", "CertAddCertificateContextToStore", "CertFreeCertificateContext"},
			{"CertCreateCRLContext", "CertAddCRLContextToStore", "CertFreeCRLContext"}, {"CertCreateCTLContext", "CertAddCTLContextToStore", "CertFreeCTLContext"}};
		const auto elements = call[1] ? read_elements(call.read(call[1], call.u32(2))) : std::nullopt;
		const uint32_t kind = elements && !elements->empty() ? elements->front().kind - certificate_element + 1 : 0;
		if (!kind || !(call.u32(5) >> kind & 1)) {
			call.fail(error_invalid_argument);
			return;
		}
		const auto &element = elements->front();
		const auto &use = calls[kind - 1];
		const auto made = serve(registry, call, use.create, {1, call.lend(element.encoded), element.encoded.size()});
		if (!made)
			return;
		name_context(made, element.encoded);
		bool done = true;
		if (call[0])
			done = uint32_t(serve(registry, call, use.add, {call[0], made, call.u32(3), call[7]})) != 0;
		else if (call[7])
			call.store_pointer(call[7], made);
		if (call[0] || !call[7])
			serve(registry, call, use.free, {made});
		if (done && call[6])
			call.store<uint32_t>(call[6], kind);
		call.ret(done);
	});
}

void register_store_properties(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	registry.add("CertGetStoreProperty", 4, [&objects](ApiCall &call) {
		const auto store = objects.object_as<CertificateStore>(call[0]);
		if (!store || !call[3]) {
			call.fail(store ? error_invalid_argument : error_invalid_handle);
			return;
		}
		// CERT_ACCESS_STATE_WRITE_PERSIST_FLAG: whether changes stay after the store is closed.
		if (call.u32(1) == property_access) {
			const std::vector<uint8_t> state{uint8_t(!store->read_only && (store->keep || !store->file.empty()) ? 1 : 0), 0, 0, 0};
			answer_sized(call, call[2], call[3], state);
		} else if (const auto found = store->properties.find(call.u32(1)); found != store->properties.end()) {
			answer_sized(call, call[2], call[3], found->second);
		} else {
			call.fail(error_not_found);
		}
	});
	registry.add("CertSetStoreProperty", 4, [&objects](ApiCall &call) {
		const auto store = objects.object_as<CertificateStore>(call[0]);
		if (!store || call.u32(1) == property_access) {
			call.fail(store ? error_invalid_argument : error_invalid_handle);
			return;
		}
		if (call[3])
			store->properties[call.u32(1)] = blob_bytes(call, call[3]);
		else
			store->properties.erase(call.u32(1));
		call.ret(1);
	});
}

}

void register_certificate_files_api(ApiRegistry &registry, KernelContext &context)
{
	register_opening(registry, context);
	register_saving(registry, context);
	register_store_properties(registry, context);
}

}
