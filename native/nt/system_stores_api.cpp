#include "authenticode.h"
#include "certificates.h"
#include "registry.h"
#include "text.h"

#include <openssl/sha.h>

#include <array>
#include <cstring>
#include <set>

// The system stores of crypt32. What programs add to them lies in the registry, each element serialized under the SHA-1 digest of its
// encoding, where every program of the prefix finds it; the root store also has the authorities of the host, which stay there.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_file_exists = 80, error_invalid_argument = 0x80070057;
constexpr uint64_t current_user = 0x80000001, local_machine = 0x80000002;
constexpr std::array<std::u16string_view, 9> known_stores{u"My", u"Root", u"Trust", u"CA", u"TrustedPublisher", u"Disallowed", u"AuthRoot", u"TrustedPeople", u"UserDS"};

// Where the stores of a location (CERT_SYSTEM_STORE_*_ID) lie.
struct StorePlace {
	uint64_t root;
	std::u16string path;
};

StorePlace place_of(uint32_t location)
{
	constexpr uint32_t user = 1, user_policy = 7, machine_policy = 8, enterprise = 9;
	const bool own = !location || location == user || location == user_policy;
	return {own ? current_user : local_machine, location == user_policy || location == machine_policy ? u"Software\\Policies\\Microsoft\\SystemCertificates\\" :
		location == enterprise ? u"Software\\Microsoft\\EnterpriseCertificates\\" : u"Software\\Microsoft\\SystemCertificates\\"};
}

// What a system store keeps of each kind: the key, the number an element is written with, and where a store holds them.
struct KeptKind {
	std::u16string_view key;
	uint32_t element;
	std::vector<Encoding> CertificateStore::*held;
};
constexpr KeptKind kept_kinds[] = {{u"\\Certificates", certificate_element, &CertificateStore::certificates}, {u"\\CRLs", list_element, &CertificateStore::lists},
	{u"\\CTLs", trust_element, &CertificateStore::trust_lists}};

std::u16string element_path(const std::u16string &store, const Encoding &encoded, const KeptKind &kind)
{
	std::array<uint8_t, SHA_DIGEST_LENGTH> digest;
	SHA1(encoded.data(), encoded.size(), digest.data());
	std::u16string path = store + std::u16string(kind.key) + u"\\";
	for (const uint8_t byte : digest)
		for (const int shift : {4, 0})
			path.push_back(u"0123456789ABCDEF"[byte >> shift & 15]);
	return path;
}

// The properties of an element that are written, whatever their order: reading them again turns it around.
using WrittenProperties = std::map<uint32_t, std::vector<uint8_t>>;

WrittenProperties written_properties(const std::vector<uint8_t> &bytes)
{
	const auto elements = read_elements(bytes);
	const auto properties = elements && !elements->empty() ? elements->front().encoded.properties() : Encoding::Properties();
	return {properties.begin(), properties.end()};
}

// The elements the registry keeps for a store, with the properties they are written with.
std::map<Encoding, WrittenProperties> read_registry(NativeRegistry &hive, uint64_t root, const std::u16string &path, const KeptKind &kind)
{
	std::map<Encoding, WrittenProperties> found;
	uint64_t elements = 0;
	if (hive.open(root, path + std::u16string(kind.key), elements))
		return found;
	std::u16string name;
	for (uint32_t index = 0; !hive.enum_key(elements, index, name); ++index) {
		uint64_t key = 0;
		uint32_t type = 0;
		std::vector<uint8_t> bytes;
		if (hive.open(elements, name, key))
			continue;
		if (!hive.query(key, u"Blob", type, bytes))
			if (const auto read = read_elements(bytes); read && !read->empty() && read->front().kind == kind.element)
				found[read->front().encoded] = written_properties(bytes);
		hive.close(key);
	}
	hive.close(elements);
	return found;
}

// The authorities programs added to the root store. The checks of the whole process trust them from then on, as OpenSSL's store lets go of
// none, so those that are no longer in the registry are told apart.
class AddedRoots {
public:
	void trust(const Encoding &encoded)
	{
		const std::lock_guard guard(lock);
		current.insert(encoded);
		const auto certificate = known.contains(encoded) || !trust_anchors() ? X509Pointer(nullptr, X509_free) : parse_certificate(encoded);
		if (!certificate || from_host(certificate.get()))
			return;
		if (X509_STORE_add_cert(trust_anchors(), certificate.get()) == 1)
			known.insert(encoded);
	}
	bool contains(const Encoding &encoded)
	{
		const std::lock_guard guard(lock);
		return known.contains(encoded);
	}
	bool withdrawn(const Encoding &encoded)
	{
		const std::lock_guard guard(lock);
		return known.contains(encoded) && !current.contains(encoded);
	}
	void forget_current()
	{
		const std::lock_guard guard(lock);
		current.clear();
	}

private:
	static bool from_host(X509 *certificate)
	{
		const auto *anchors = X509_STORE_get0_objects(trust_anchors());
		for (int index = 0; anchors && index < sk_X509_OBJECT_num(anchors); ++index)
			if (const auto *anchor = X509_OBJECT_get0_X509(sk_X509_OBJECT_value(anchors, index)); anchor && !X509_cmp(anchor, certificate))
				return true;
		return false;
	}
	std::mutex lock;
	std::set<Encoding> known, current;
};

AddedRoots &added_roots()
{
	static AddedRoots roots;
	return roots;
}

void trust_registry_roots(NativeRegistry &hive)
{
	added_roots().forget_current();
	for (const uint64_t root : {current_user, local_machine})
		for (const auto &[encoded, properties] : read_registry(hive, root, place_of(1).path + u"Root", kept_kinds[0]))
			added_roots().trust(encoded);
}

// What a store has in the registry, and what came from elsewhere and is not written there.
struct KeptStore {
	NativeRegistry &hive;
	uint64_t root;
	std::u16string path;
	bool anchors;
	std::set<Encoding> supplied;
	std::map<Encoding, WrittenProperties> written[std::size(kept_kinds)];

	void read(CertificateStore &store)
	{
		for (size_t kind = 0; kind < std::size(kept_kinds); ++kind) {
			auto &held = store.*kept_kinds[kind].held;
			auto now = read_registry(hive, root, path, kept_kinds[kind]);
			std::erase_if(held, [&](const Encoding &encoded) { return written[kind].contains(encoded) && !now.contains(encoded); });
			written[kind] = std::move(now);
			for (const auto &[encoded, properties] : written[kind]) {
				if (const auto at = std::find(held.begin(), held.end(), encoded); at != held.end())
					at->inherit(encoded, true);
				else
					hold_element(held, encoded);
				if (anchors && !kind)
					added_roots().trust(encoded);
			}
		}
	}
	// Brings the registry up to what the store holds now.
	void write(const CertificateStore &store)
	{
		for (size_t kind = 0; kind < std::size(kept_kinds); ++kind) {
			const auto &held = store.*kept_kinds[kind].held;
			for (const auto &encoded : held) {
				const auto known = written[kind].find(encoded);
				if (known == written[kind].end() && supplied.contains(encoded))
					continue;
				const auto bytes = written_element(kept_kinds[kind].element, encoded);
				auto properties = written_properties(bytes);
				if (known != written[kind].end() && known->second == properties)
					continue;
				uint64_t key = 0;
				uint32_t disposition = 0;
				if (hive.create(root, element_path(path, encoded, kept_kinds[kind]), key, disposition))
					continue;
				hive.set(key, u"Blob", 3, bytes);
				hive.close(key);
				written[kind][encoded] = std::move(properties);
				if (anchors && !kind)
					added_roots().trust(encoded);
			}
			std::erase_if(written[kind], [&](const auto &entry) {
				if (std::find(held.begin(), held.end(), entry.first) != held.end())
					return false;
				hive.remove_tree(root, element_path(path, entry.first, kept_kinds[kind]));
				return true;
			});
		}
	}
};

std::vector<uint8_t> wide_bytes(std::u16string_view text)
{
	std::vector<uint8_t> bytes((text.size() + 1) * 2);
	std::memcpy(bytes.data(), text.data(), text.size() * 2);
	return bytes;
}

bool is_known(std::u16string_view name)
{
	return std::any_of(known_stores.begin(), known_stores.end(), [&](const auto &known) { return equal_fold(name, known); });
}

void register_opening(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	auto &objects = context.objects;
	registry.wrap("CertOpenStore", 5, [&objects, &hive](ApiCall &call, const ApiHandler &previous) {
		constexpr uint64_t system_provider = 10;
		constexpr uint32_t read_only = 0x8000, existing_only = 0x4000, new_only = 0x2000, delete_store = 0x10;
		if (call[0] != system_provider || !call[4]) {
			previous(call);
			return;
		}
		const uint32_t flags = call.u32(3);
		const auto name = call.wide(call[4], 512);
		const auto place = place_of(flags >> 16 & 0xff);
		uint64_t key = 0;
		const bool written = !hive.open(place.root, place.path + name, key);
		if (written)
			hive.close(key);
		if ((flags & delete_store) || (flags & new_only && written) || (flags & existing_only && !written && !is_known(name))) {
			const bool deleted = flags & delete_store && written;
			if (deleted)
				hive.remove_tree(place.root, place.path + name);
			// Deleting a store hands no store out; the last error tells that it went well.
			call.fail(deleted ? 0 : flags & new_only && !(flags & delete_store) ? error_file_exists : error_file_not_found, 0);
			return;
		}
		previous(call);
		const auto store = objects.object_as<CertificateStore>(call.result);
		if (!store)
			return;
		const bool anchors = equal_fold(name, u"Root");
		if (anchors)
			std::erase_if(store->certificates, [](const Encoding &encoded) { return added_roots().contains(encoded); });
		// The stores of the user show those of the computer as well, but for the personal one.
		if (place.root == current_user && !equal_fold(name, u"My"))
			KeptStore{hive, local_machine, place.path + name, anchors, {}, {}}.read(*store);
		auto kept = std::make_shared<KeptStore>(KeptStore{hive, place.root, place.path + name, anchors, {store->certificates.begin(), store->certificates.end()}, {}});
		kept->supplied.insert(store->lists.begin(), store->lists.end());
		kept->supplied.insert(store->trust_lists.begin(), store->trust_lists.end());
		kept->read(*store);
		store->read_only = flags & read_only;
		store->reread = [kept](CertificateStore &stale) { kept->read(stale); };
		store->keep = [kept](const CertificateStore &changed) { kept->write(changed); };
	});
	// CertOpenSystemStore opens the current user's store of that name; the cryptographic provider it takes is not needed.
	for (const bool wide : {false, true})
		registry.wrap(wide ? "CertOpenSystemStoreW" : "CertOpenSystemStoreA", 2, [wide, &registry](ApiCall &call, const ApiHandler &previous) {
			if (!call[1]) {
				previous(call);
				return;
			}
			const auto name = wide ? call.wide(call[1], 512) : from_ansi(call.narrow(call[1], 512), system_ansi_page());
			call.ret(serve(registry, call, "CertOpenStore", {10, 0, 0, 1 << 16, call.lend(wide_bytes(name))}));
		});
	for (const bool wide : {false, true})
		registry.add(wide ? "CertAddEncodedCertificateToSystemStoreW" : "CertAddEncodedCertificateToSystemStoreA", 3, [wide, &registry](ApiCall &call) {
			constexpr uint32_t use_existing = 2;
			const auto store = serve(registry, call, wide ? "CertOpenSystemStoreW" : "CertOpenSystemStoreA", {0, call[0]});
			const bool added = store && uint32_t(serve(registry, call, "CertAddEncodedCertificateToStore", {store, 1, call[1], call[2], use_existing, 0}));
			if (store)
				serve(registry, call, "CertCloseStore", {store, 0});
			call.ret(added);
		});
	// A chain is trusted up to the authorities that are in the root store when it is built.
	registry.wrap("CertGetCertificateChain", 8, [&hive](ApiCall &call, const ApiHandler &previous) {
		trust_registry_roots(hive);
		previous(call);
	});
}

void register_listing(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	// The guest's copies of what a callback is shown, for as long as it runs.
	class Shown {
	public:
		explicit Shown(KernelContext &context, ApiCall &call) : context(context), call(call) {}
		Shown(const Shown &) = delete;
		~Shown()
		{
			for (const auto block : blocks)
				context.allocator.release(block);
		}
		uint64_t put(const std::vector<uint8_t> &bytes)
		{
			const auto block = context.allocator.allocate(bytes.size(), true);
			if (block) {
				call.write(block, bytes);
				blocks.push_back(block);
			}
			return block;
		}

	private:
		KernelContext &context;
		ApiCall &call;
		std::vector<uint64_t> blocks;
	};
	const auto ask = [&context](uint64_t function, std::vector<uint64_t> arguments) {
		const auto result = context.call(function, arguments);
		if (result.stop != NativeStop::returned)
			throw result;
		return uint32_t(result.value) != 0;
	};
	// CertEnumSystemStore(flags, location, argument, callback(name, flags, information, reserved, argument)).
	registry.add("CertEnumSystemStore", 4, [&context, &hive, ask](ApiCall &call) {
		if (!call[3]) {
			call.fail(error_invalid_argument);
			return;
		}
		const auto place = place_of(call.u32(0) >> 16 & 0xff);
		std::vector<std::u16string> names(known_stores.begin(), known_stores.end());
		uint64_t key = 0;
		if (!hive.open(place.root, place.path.substr(0, place.path.size() - 1), key)) {
			std::u16string name;
			for (uint32_t index = 0; !hive.enum_key(key, index, name); ++index)
				if (!is_known(name))
					names.push_back(name);
			hive.close(key);
		}
		for (const auto &name : names) {
			Shown shown(context, call);
			if (!ask(call[3], {shown.put(wide_bytes(name)), call.u32(0) & 0xffff0000U, shown.put({4, 0, 0, 0}), 0, call[2]})) {
				call.ret(0);
				return;
			}
		}
		call.ret(1);
	});
	// CertEnumPhysicalStore(store, flags, argument, callback(store, flags, name, information, reserved, argument)): the one part a system
	// store has, ".Default", in the registry.
	registry.add("CertEnumPhysicalStore", 4, [&context, ask](ApiCall &call) {
		if (!call[0] || !call[3]) {
			call.fail(error_invalid_argument);
			return;
		}
		const size_t width = call.pointer_width();
		Layout layout(width);
		layout.dword();
		const auto provider = layout.pointer();
		layout.dword();
		layout.dword();
		const auto parameters = layout.blob();
		layout.dword();
		layout.dword();
		Shown shown(context, call);
		const auto name = wide_bytes(call.wide(call[0], 512));
		const std::string text = "SystemRegistry";
		std::vector<uint8_t> information(layout.size());
		const uint32_t size = uint32_t(layout.size()), length = uint32_t(name.size());
		const uint64_t provider_name = shown.put({text.c_str(), text.c_str() + text.size() + 1}), copy = shown.put(name);
		std::memcpy(information.data(), &size, 4);
		std::memcpy(information.data() + provider, &provider_name, width);
		std::memcpy(information.data() + parameters.first, &length, 4);
		std::memcpy(information.data() + parameters.second, &copy, width);
		call.ret(ask(call[3], {copy, call.u32(1) & 0xffff0000U, shown.put(wide_bytes(u".Default")), shown.put(information), 0, call[2]}));
	});
	registry.add("CertRegisterSystemStore", 4, [&hive](ApiCall &call) {
		constexpr uint32_t new_only = 0x2000;
		const auto place = place_of(call.u32(1) >> 16 & 0xff);
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (const uint32_t error = call[0] ? hive.create(place.root, place.path + call.wide(call[0], 512), key, disposition) : error_invalid_argument) {
			call.fail(error);
			return;
		}
		hive.close(key);
		// REG_OPENED_EXISTING_KEY.
		if (call.u32(1) & new_only && disposition == 2)
			call.fail(error_file_exists);
		else
			call.ret(1);
	});
	registry.add("CertUnregisterSystemStore", 2, [&hive](ApiCall &call) {
		const auto place = place_of(call.u32(1) >> 16 & 0xff);
		const auto path = call[0] ? place.path + call.wide(call[0], 512) : std::u16string();
		uint64_t key = 0;
		if (path.empty() || hive.open(place.root, path, key)) {
			call.fail(path.empty() ? error_invalid_argument : error_file_not_found);
			return;
		}
		hive.close(key);
		if (const uint32_t error = hive.remove_tree(place.root, path))
			call.fail(error);
		else
			call.ret(1);
	});
}

}

bool withdrawn_root(const Encoding &certificate) { return added_roots().withdrawn(certificate); }

void register_system_stores_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	register_opening(registry, context, hive);
	register_listing(registry, context, hive);
	trust_registry_roots(hive);
}

}
