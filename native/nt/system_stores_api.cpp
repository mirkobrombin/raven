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
constexpr uint32_t certificate_element = 32, list_element = 33;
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

std::u16string element_path(const std::u16string &store, const Encoding &encoded, bool list)
{
	std::array<uint8_t, SHA_DIGEST_LENGTH> digest;
	SHA1(encoded.data(), encoded.size(), digest.data());
	std::u16string path = store + (list ? u"\\CRLs\\" : u"\\Certificates\\");
	for (const uint8_t byte : digest)
		for (const int shift : {4, 0})
			path.push_back(u"0123456789ABCDEF"[byte >> shift & 15]);
	return path;
}

// The elements the registry keeps for a store, with the bytes they are written in.
std::map<Encoding, std::vector<uint8_t>> read_registry(NativeRegistry &hive, uint64_t root, const std::u16string &path, bool list)
{
	std::map<Encoding, std::vector<uint8_t>> found;
	uint64_t elements = 0;
	if (hive.open(root, path + (list ? u"\\CRLs" : u"\\Certificates"), elements))
		return found;
	std::u16string name;
	for (uint32_t index = 0; !hive.enum_key(elements, index, name); ++index) {
		uint64_t key = 0;
		uint32_t type = 0;
		std::vector<uint8_t> bytes;
		if (hive.open(elements, name, key))
			continue;
		if (!hive.query(key, u"Blob", type, bytes))
			if (const auto read = read_elements(bytes); read && !read->empty() && read->front().kind == (list ? list_element : certificate_element)) {
				keep_properties(read->front());
				found[read->front().encoded] = std::move(bytes);
			}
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
		for (const auto &[encoded, bytes] : read_registry(hive, root, place_of(1).path + u"Root", false))
			added_roots().trust(encoded);
}

// What a store has in the registry, and what came from elsewhere and is not written there.
struct KeptStore {
	NativeRegistry &hive;
	uint64_t root;
	std::u16string path;
	bool anchors;
	std::set<Encoding> supplied;
	std::map<Encoding, std::vector<uint8_t>> written[2];

	void read(CertificateStore &store)
	{
		for (const bool list : {false, true}) {
			auto &held = list ? store.lists : store.certificates;
			auto now = read_registry(hive, root, path, list);
			std::erase_if(held, [&](const Encoding &encoded) { return written[list].contains(encoded) && !now.contains(encoded); });
			written[list] = std::move(now);
			for (const auto &[encoded, bytes] : written[list]) {
				if (std::find(held.begin(), held.end(), encoded) == held.end())
					held.push_back(encoded);
				if (anchors && !list)
					added_roots().trust(encoded);
			}
		}
	}
	// Brings the registry up to what the store holds now.
	void write(const CertificateStore &store)
	{
		for (const bool list : {false, true}) {
			const auto &held = list ? store.lists : store.certificates;
			for (const auto &encoded : held) {
				const auto known = written[list].find(encoded);
				if (known == written[list].end() && supplied.contains(encoded))
					continue;
				auto bytes = written_element(list ? list_element : certificate_element, encoded);
				if (known != written[list].end() && known->second == bytes)
					continue;
				uint64_t key = 0;
				uint32_t disposition = 0;
				if (hive.create(root, element_path(path, encoded, list), key, disposition))
					continue;
				hive.set(key, u"Blob", 3, bytes);
				hive.close(key);
				written[list][encoded] = std::move(bytes);
				if (anchors && !list)
					added_roots().trust(encoded);
			}
			std::erase_if(written[list], [&](const auto &entry) {
				if (std::find(held.begin(), held.end(), entry.first) != held.end())
					return false;
				hive.remove_tree(root, element_path(path, entry.first, list));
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
