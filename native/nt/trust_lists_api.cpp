// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "certificate_codec.h"
#include "certificates.h"

#include <openssl/pkcs7.h>

#include <cstring>
#include <set>
#include <tuple>

// The trust lists of crypt32: lists of things, named by their hashes, that somebody vouches for. Each is the content of a signed message.
// Their contexts, the stores that hold them, and what is found in them.

namespace raven {

namespace {

constexpr uint32_t error_success = 0, error_access_denied = 5, error_invalid_handle = 6, error_invalid_data = 13, error_invalid_argument = 0x80070057, error_not_found = 0x80092004;
constexpr uint32_t both_encodings = 0x10001, trust_list_structure = 37;
constexpr uint32_t without_message = 4, without_entries = 8, for_search = 2;
constexpr uint32_t any_subject = 1, certificate_subject = 2;

using Bytes = std::vector<uint8_t>;

// Where the fields of CTL_INFO and of its CTL_ENTRY are.
struct ListLayout {
	size_t usage_count, usages, this_update, next_update, algorithm, entry_count, entries, entry_size;
	std::pair<size_t, size_t> name, number, parameters;

	explicit ListLayout(size_t width) : entry_size(4 * width)
	{
		Layout info(width);
		info.dword();
		std::tie(usage_count, usages) = info.blob();
		name = info.blob();
		number = info.blob();
		this_update = info.reserve(8, 4);
		next_update = info.reserve(8, 4);
		algorithm = info.pointer();
		parameters = info.blob();
		entry_count = info.dword();
		entries = info.pointer();
	}
};

// Who signed a list: the encoded name of the issuer, and the number of the certificate with its last byte first.
using Signer = std::pair<Bytes, Bytes>;

// A trust list as its message has it.
struct TrustList {
	std::vector<std::string> usages;
	Bytes name;
	uint64_t this_update = 0;
	std::string algorithm;
	std::vector<Bytes> subjects;
	std::set<Signer> signers;

	bool allows(const std::string &usage) const { return std::find(usages.begin(), usages.end(), usage) != usages.end(); }
	// Whether two are the same list at different times.
	bool same_series(const TrustList &other) const
	{
		const auto sorted = [](std::vector<std::string> names) { std::sort(names.begin(), names.end()); return names; };
		return sorted(usages) == sorted(other.usages) && name == other.name && signers == other.signers;
	}
};

std::set<Signer> signers_of(std::span<const uint8_t> message)
{
	const unsigned char *at = message.data();
	const std::unique_ptr<PKCS7, decltype(&PKCS7_free)> parsed(d2i_PKCS7(nullptr, &at, long(message.size())), PKCS7_free);
	std::set<Signer> found;
	if (!parsed || !PKCS7_type_is_signed(parsed.get()))
		return found;
	const auto *const signers = PKCS7_get_signer_info(parsed.get());
	for (int index = 0; signers && index < sk_PKCS7_SIGNER_INFO_num(signers); ++index) {
		const auto *const identity = sk_PKCS7_SIGNER_INFO_value(signers, index)->issuer_and_serial;
		auto serial = asn1_bytes(identity->serial);
		std::reverse(serial.begin(), serial.end());
		found.emplace(der_encoding(i2d_X509_NAME, identity->issuer), std::move(serial));
	}
	return found;
}

std::optional<TrustList> parse_trust_list(const Bytes &message)
{
	const auto place = trust_list_in(message);
	const auto image = place ? decode_structure(trust_list_structure, Bytes(message.begin() + ptrdiff_t(place->first), message.begin() + ptrdiff_t(place->first + place->second)), 8, false) : std::nullopt;
	if (!image)
		return std::nullopt;
	const HostStructure held(*image);
	const ListLayout layout(8);
	TrustList list;
	for (uint32_t index = 0; index < held.number(layout.usage_count); ++index)
		list.usages.push_back(held.narrow(held.pointer(held.pointer(layout.usages) + index * 8)));
	list.name = held.blob(layout.name.first);
	list.this_update = uint64_t(held.number(layout.this_update)) | uint64_t(held.number(layout.this_update + 4)) << 32;
	list.algorithm = held.narrow(held.pointer(layout.algorithm));
	for (uint32_t index = 0; index < held.number(layout.entry_count); ++index)
		list.subjects.push_back(held.blob(held.pointer(layout.entries) + index * layout.entry_size));
	list.signers = signers_of(message);
	return list;
}

// Where the entries lie in the encoding of a list: each as a whole, its subject, and the set of its attributes, which may have none.
struct EntryPlace {
	std::pair<size_t, size_t> whole, subject, attributes{};
};

std::vector<EntryPlace> entry_places(std::span<const uint8_t> content)
{
	constexpr uint8_t octets = 0x04, sequence = 0x30, set = 0x31, utc = 0x17, generalized = 0x18;
	std::vector<EntryPlace> places;
	const auto whole = first_element(content);
	size_t at = whole.content;
	const size_t end = whole.size();
	const auto next = [&] { return at < end ? first_element(content.subspan(at, end - at)) : DerElement(); };
	// The entries follow the last time and the algorithm of the subjects.
	bool timed = false;
	DerElement element;
	for (; (element = next()) && !(timed && element.tag == sequence); at += element.size())
		timed = timed || element.tag == utc || element.tag == generalized;
	if (!element)
		return places;
	at += element.size();
	if (!(element = next()) || element.tag != sequence)
		return places;
	const size_t last = at + element.size();
	for (at += element.content; at < last;) {
		const auto entry = first_element(content.subspan(at, last - at));
		const auto subject = entry ? first_element(content.subspan(at + entry.content, entry.length)) : DerElement();
		if (!subject || subject.tag != octets)
			break;
		EntryPlace place{{at, entry.size()}, {at + entry.content + subject.content, subject.length}};
		const size_t behind = at + entry.content + subject.size();
		if (const auto attributes = first_element(content.subspan(behind, at + entry.size() - behind)); attributes && attributes.tag == set)
			place.attributes = {behind, attributes.size()};
		places.push_back(place);
		at += entry.size();
	}
	return places;
}

// The contexts of trust lists programs hold. CTL_CONTEXT begins as CERT_CONTEXT does; the open message of the list and the list itself
// follow.
class TrustContexts {
public:
	explicit TrustContexts(KernelContext &context) : context(context), held(context.allocator) {}
	uint64_t create(ApiCall &call, const Encoding &encoded, uint64_t store, uint32_t flags = 0)
	{
		const auto place = trust_list_in(encoded);
		const size_t width = call.pointer_width();
		const auto image = place ? decode_structure(trust_list_structure, Bytes(encoded.begin() + ptrdiff_t(place->first), encoded.begin() + ptrdiff_t(place->first + place->second)), width, false) : std::nullopt;
		if (!image)
			return 0;
		const size_t head = 8 * width, bytes_at = head + (image->bytes.size() + 7) / 8 * 8;
		if (!store)
			store = no_store();
		const auto made = held.create(call, encoded, [&](uint64_t base) {
			Bytes block(bytes_at + encoded.size());
			const auto put = [&](size_t at, uint64_t value, size_t size) { std::memcpy(block.data() + at, &value, size); };
			put(0, both_encodings, 4);
			put(width, base + bytes_at, width);
			put(2 * width, encoded.size(), 4);
			put(3 * width, base + head, width);
			put(4 * width, store, width);
			put(6 * width, base + bytes_at + place->first, width);
			put(7 * width, place->second, 4);
			const auto info = image->placed(base + head, width);
			std::copy(info.begin(), info.end(), block.begin() + ptrdiff_t(head));
			if (flags & (without_entries | for_search)) {
				const ListLayout layout(width);
				put(head + layout.entry_count, 0, 4);
				put(head + layout.entries, 0, width);
			}
			std::copy(encoded.begin(), encoded.end(), block.begin() + ptrdiff_t(bytes_at));
			return block;
		});
		if (made && !(flags & (without_message | for_search)))
			call.store_pointer(made + 5 * width, open_message(made + bytes_at, encoded.size()));
		if (made && (flags & for_search)) {
			const std::lock_guard guard(lock);
			searchable.insert(made);
		}
		return made;
	}
	uint64_t share(uint64_t list) { return held.share(list); }
	void release(ApiCall &call, uint64_t list)
	{
		held.release(list, [&] {
			if (const auto message = call.load_pointer(list + 5 * call.pointer_width()))
				guest("CryptMsgClose", {message});
			const std::lock_guard guard(lock);
			searchable.erase(list);
		});
	}
	bool is_searchable(uint64_t list)
	{
		const std::lock_guard guard(lock);
		return searchable.contains(list);
	}

private:
	// The messages are crypt32's own work in the program.
	uint64_t guest(const char *name, std::initializer_list<uint64_t> arguments)
	{
		const auto function = context.modules.resolve(PEImport{"crypt32.dll", name, 0, false, 0});
		const auto result = context.call(function, std::span(arguments.begin(), arguments.size()));
		if (result.stop != NativeStop::returned)
			throw result;
		return result.value;
	}
	uint64_t open_message(uint64_t bytes, size_t size)
	{
		const auto message = guest("CryptMsgOpenToDecode", {both_encodings, 0, 0, 0, 0, 0});
		if (message && !uint32_t(guest("CryptMsgUpdate", {message, bytes, size, 1}))) {
			guest("CryptMsgClose", {message});
			return 0;
		}
		return message;
	}
	// A context that is in no store still names one, which holds nothing.
	uint64_t no_store()
	{
		const std::lock_guard guard(lock);
		if (!empty_store)
			empty_store = context.objects.add_object(std::make_shared<CertificateStore>()).value;
		return empty_store;
	}

	KernelContext &context;
	HeldContexts held;
	std::mutex lock;
	std::set<uint64_t> searchable;
	uint64_t empty_store = 0;
};

using SharedContexts = std::shared_ptr<TrustContexts>;

size_t next_place(ApiCall &call, TrustContexts &contexts, const std::vector<Encoding> &lists, uint64_t previous)
{
	struct Release {
		ApiCall &call;
		TrustContexts &contexts;
		void release(uint64_t list) { contexts.release(call, list); }
	} release{call, contexts};
	return after_previous(call, release, lists, previous);
}

// ---- what a list says about a subject ----

// CertFindSubjectInCTL's subject: CTL_ANY_SUBJECT_INFO, the hash and maybe its algorithm, or a certificate, whose hash is the list's kind.
std::optional<size_t> find_subject(ApiCall &call, const TrustList &list, uint32_t type, uint64_t subject)
{
	Bytes wanted;
	if (type == any_subject) {
		const size_t width = call.pointer_width();
		const auto algorithm = call.load_pointer(subject);
		if (algorithm && call.narrow(algorithm) != list.algorithm)
			return std::nullopt;
		wanted = blob_bytes(call, subject + 3 * width);
	} else {
		const std::unique_ptr<ASN1_OBJECT, decltype(&ASN1_OBJECT_free)> name(OBJ_txt2obj(list.algorithm.c_str(), 1), ASN1_OBJECT_free);
		const auto *const kind = name ? EVP_get_digestbyobj(name.get()) : nullptr;
		const auto certificate = certificate_encoding(call, subject);
		if (!kind)
			return std::nullopt;
		wanted.resize(size_t(EVP_MD_get_size(kind)));
		EVP_Digest(certificate.data(), certificate.size(), wanted.data(), nullptr, kind, nullptr);
	}
	const auto at = std::find(list.subjects.begin(), list.subjects.end(), wanted);
	return at == list.subjects.end() ? std::nullopt : std::optional(size_t(at - list.subjects.begin()));
}

void register_subjects(ApiRegistry &registry, const SharedContexts &contexts)
{
	registry.add("CertFindSubjectInCTL", 5, [](ApiCall &call) {
		const uint32_t type = call.u32(1);
		if ((type != any_subject && type != certificate_subject) || !call[2] || !call[3]) {
			call.fail(error_invalid_argument, 0);
			return;
		}
		const size_t width = call.pointer_width();
		const ListLayout layout(width);
		const auto info = call.load_pointer(call[3] + 3 * width);
		const auto list = parse_trust_list(certificate_encoding(call, call[3]));
		const auto found = list ? find_subject(call, *list, type, call[2]) : std::nullopt;
		if (found && *found < call.load<uint32_t>(info + layout.entry_count))
			call.ret(call.load_pointer(info + layout.entries) + *found * layout.entry_size);
		else
			call.fail(error_not_found, 0);
	});
	const auto put_blob = [](ApiCall &call, uint64_t blob, uint64_t content, std::pair<size_t, size_t> place) {
		if (!blob)
			return;
		call.store<uint32_t>(blob, uint32_t(place.second));
		call.store_pointer(blob + call.pointer_width(), place.second ? content + place.first : 0);
	};
	const auto content_of = [](ApiCall &call, uint64_t list) {
		const size_t width = call.pointer_width();
		const auto at = call.load_pointer(list + 6 * width);
		return std::pair(at, call.read(at, call.load<uint32_t>(list + 7 * width)));
	};
	// CertFindSubjectInSortedCTL(subject, list, flags, reserved, attributes), for a context that was made for searches.
	registry.add("CertFindSubjectInSortedCTL", 5, [contexts, content_of, put_blob](ApiCall &call) {
		if (!call[0] || !call[1] || call[2] || call[3] || !contexts->is_searchable(call[1])) {
			call.fail(error_invalid_argument);
			return;
		}
		const auto wanted = blob_bytes(call, call[0]);
		const auto [at, content] = content_of(call, call[1]);
		for (const auto &entry : entry_places(content))
			if (std::ranges::equal(std::span(content).subspan(entry.subject.first, entry.subject.second), wanted)) {
				put_blob(call, call[4], at, entry.attributes);
				call.ret(1);
				return;
			}
		put_blob(call, call[4], 0, {});
		call.fail(error_not_found);
	});
	// CertEnumSubjectInSortedCTL(list, next, subject, attributes): the program keeps where the walk stands.
	registry.add("CertEnumSubjectInSortedCTL", 4, [contexts, content_of, put_blob](ApiCall &call) {
		if (!call[0] || !call[1] || !contexts->is_searchable(call[0])) {
			call.fail(error_invalid_argument);
			return;
		}
		const auto [at, content] = content_of(call, call[0]);
		const auto places = entry_places(content);
		const uint64_t next = call.load_pointer(call[1]);
		if (next >= places.size()) {
			call.store_pointer(call[1], 0);
			call.fail(error_not_found);
			return;
		}
		put_blob(call, call[2], at, places[next].subject);
		put_blob(call, call[3], at, places[next].attributes);
		call.store_pointer(call[1], next + 1);
		call.ret(1);
	});
}

// ---- contexts and stores ----

uint32_t place_list(CertificateStore &asked, const Encoding &encoded, uint32_t disposition, Encoding &kept)
{
	const auto list = parse_trust_list(encoded);
	if (!list)
		return error_invalid_data;
	auto *const receiving = asked.receiving();
	if (!receiving)
		return error_no_receiving_store;
	auto &store = *receiving;
	const uint32_t error = store.read_only ? error_access_denied : place_in_store(store.trust_lists, encoded, disposition, [&](const Encoding &held) {
		const auto other = parse_trust_list(held);
		return other && list->same_series(*other);
	}, [&](const Encoding &held) {
		const auto other = parse_trust_list(held);
		return !other || list->this_update > other->this_update;
	}, kept);
	if (!error)
		store.changed();
	return error;
}

void register_contexts(ApiRegistry &registry, KernelContext &context, const SharedContexts &contexts)
{
	auto &objects = context.objects;
	const auto create = [contexts](ApiCall &call, uint32_t encoding, uint64_t bytes, uint32_t size, uint32_t flags) {
		if (!encoding) {
			call.fail(error_invalid_argument, 0);
			return;
		}
		if (const auto made = bytes ? contexts->create(call, call.read(bytes, size), 0, flags) : 0)
			call.ret(made);
		else
			call.fail(error_invalid_data, 0);
	};
	registry.add("CertCreateCTLContext", 3, [create](ApiCall &call) { create(call, call.u32(0), call[1], call.u32(2), 0); });
	// CertCreateContext(type, encoding, bytes, size, flags, parameters) makes the context of any element.
	registry.add("CertCreateContext", 6, [create, &registry](ApiCall &call) {
		switch (call.u32(0)) {
		case 1: call.ret(serve(registry, call, "CertCreateCertificateContext", {call[1], call[2], call[3]})); break;
		case 2: call.ret(serve(registry, call, "CertCreateCRLContext", {call[1], call[2], call[3]})); break;
		case 3: create(call, call.u32(1), call[2], call.u32(3), call.u32(4)); break;
		default: call.fail(error_invalid_argument, 0); break;
		}
	});
	registry.add("CertDuplicateCTLContext", 1, [contexts](ApiCall &call) { call.ret(contexts->share(call[0])); });
	registry.add("CertFreeCTLContext", 1, [contexts](ApiCall &call) {
		if (call[0])
			contexts->release(call, call[0]);
		call.ret(1);
	});
	const auto add = [&objects, contexts](ApiCall &call, const Encoding &encoded, uint32_t disposition, uint64_t out, bool link = false) {
		constexpr uint32_t use_existing = 2, add_always = 4;
		const auto store = objects.object_as<CertificateStore>(call[0]);
		Encoding kept = encoded;
		const uint32_t before = call.last_error();
		if (const uint32_t error = store ? place_list(*store, encoded, disposition, kept) : call[0] ? error_invalid_handle : 0; error) {
			call.fail(error);
			return;
		}
		if (out)
			call.store_pointer(out, contexts->create(call, kept, call[0]));
		// The search for a list that would be the same leaves its error, and a link that needs none leaves the caller's.
		call.set_last_error(link && disposition == add_always ? before
			: !store || disposition == use_existing || disposition == add_always ? error_success : error_not_found);
		call.ret(1);
	};
	registry.add("CertAddEncodedCTLToStore", 6, [add](ApiCall &call) {
		if (!call.u32(1)) {
			call.fail(error_invalid_argument);
			return;
		}
		const Encoding encoded(call[2] ? call.read(call[2], call.u32(3)) : Bytes());
		if (trust_list_in(encoded))
			add(call, encoded, call.u32(4), call[5]);
		else
			call.fail(error_invalid_data);
	});
	// A link is the element itself, and shares its properties; otherwise the store gets one of its own.
	for (const bool link : {false, true})
		registry.add(link ? "CertAddCTLLinkToStore" : "CertAddCTLContextToStore", 4, [add, link](ApiCall &call) {
			if (!call[1]) {
				call.fail(error_invalid_argument);
				return;
			}
			const auto element = certificate_encoding(call, call[1]);
			add(call, link ? element : element.apart(), call.u32(2), call[3], link);
		});
	// The context is released whether or not its store still holds the list.
	registry.add("CertDeleteCTLFromStore", 1, [&objects, contexts](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_argument);
			return;
		}
		if (const auto store = objects.object_as<CertificateStore>(call.load_pointer(call[0] + 4 * call.pointer_width())))
			store->remove_trust_list(certificate_encoding(call, call[0]));
		contexts->release(call, call[0]);
		call.ret(1);
	});
	registry.add("CertEnumCTLsInStore", 2, [&objects, contexts](ApiCall &call) {
		const auto store = objects.object_as<CertificateStore>(call[0]);
		const auto lists = store ? store->all_trust_lists() : std::vector<Encoding>();
		const size_t next = next_place(call, *contexts, lists, call[1]);
		if (next < lists.size())
			call.ret(contexts->create(call, lists[next], call[0]));
		else
			call.fail(store ? error_not_found : error_invalid_handle, 0);
	});
	registry.add("CertGetCTLContextProperty", 4, [&objects](ApiCall &call) { answer_property(call, objects, ElementKind::trust_list); });
	for (const auto &[name, model, count] : {std::tuple<const char *, const char *, uint32_t>{"CertSetCTLContextProperty", "CertSetCertificateContextProperty", 4},
			{"CertEnumCTLContextProperties", "CertEnumCertificateContextProperties", 2}})
		if (const auto found = registry.find(model))
			registry.add(name, count, found->second);
}

// ---- searches ----

// CTL_FIND_USAGE_PARA: the purposes, the name and the signer a list has to have. What its size leaves out asks for nothing.
struct WantedUse {
	static constexpr uint32_t no_name = 0xffffffff;
	std::vector<std::string> usages;
	std::optional<Bytes> name;
	bool unsigned_only = false, exactly = false;
	std::optional<Signer> signer;

	WantedUse(ApiCall &call, uint64_t from, bool exactly) : exactly(exactly)
	{
		const size_t width = call.pointer_width();
		const uint32_t size = from ? call.load<uint32_t>(from) : 0;
		if (size >= 3 * width)
			for (uint32_t index = 0; index < call.load<uint32_t>(from + width); ++index)
				usages.push_back(call.narrow(call.load_pointer(call.load_pointer(from + 2 * width) + index * width)));
		if (size >= 5 * width && call.load<uint32_t>(from + 3 * width))
			name = call.load<uint32_t>(from + 3 * width) == no_name ? Bytes() : blob_bytes(call, from + 3 * width);
		if (const uint64_t by = size >= 6 * width ? call.load_pointer(from + 5 * width) : 0; by == (width == 4 ? 0xffffffffU : UINT64_MAX)) {
			unsigned_only = true;
		} else if (by) {
			// CERT_INFO: the version, the number, the algorithm with its parameters, and the issuer.
			auto number = blob_bytes(call, by + width);
			signer.emplace(blob_bytes(call, by + 6 * width), std::move(number));
		}
	}
	bool met_by(const TrustList &list) const
	{
		return std::all_of(usages.begin(), usages.end(), [&](const auto &usage) { return list.allows(usage); }) && (!exactly || usages.size() == list.usages.size()) &&
			(!name || *name == list.name) && (!unsigned_only || list.signers.empty()) && (!signer || list.signers.contains(*signer));
	}
};

void register_searches(ApiRegistry &registry, KernelContext &context, const SharedContexts &contexts)
{
	auto &objects = context.objects;
	// CertFindCTLInStore(store, encoding, flags, type, parameter, previous).
	registry.add("CertFindCTLInStore", 6, [&objects, contexts](ApiCall &call) {
		constexpr uint32_t find_any = 0, find_sha1 = 1, find_md5 = 2, find_usage = 3, find_subject_of = 4, find_existing = 5, same_usage = 1;
		const auto store = objects.object_as<CertificateStore>(call[0]);
		const auto lists = store ? store->all_trust_lists() : std::vector<Encoding>();
		size_t next = next_place(call, *contexts, lists, call[5]);
		const uint32_t type = call.u32(3);
		if (!store || (type != find_any && type <= find_existing && !call[4])) {
			call.fail(store ? error_invalid_argument : error_invalid_handle, 0);
			return;
		}
		const size_t width = call.pointer_width();
		const auto hash = type == find_sha1 || type == find_md5 ? blob_bytes(call, call[4]) : Bytes();
		const auto existing = type == find_existing ? parse_trust_list(certificate_encoding(call, call[4])) : std::nullopt;
		const uint64_t use = type == find_usage ? call[4] : type == find_subject_of ? call.load_pointer(call[4] + width) : 0;
		const WantedUse wanted(call, use, use && (call.u32(2) & same_usage));
		for (; type <= find_existing && next < lists.size(); ++next) {
			const auto list = parse_trust_list(lists[next]);
			if (!list || !wanted.met_by(*list))
				continue;
			const bool match = type == find_any || type == find_usage || (existing && existing->same_series(*list)) ||
				((type == find_sha1 || type == find_md5) && hash == worked_out_property(ElementKind::trust_list, lists[next], type == find_sha1 ? property_sha1 : property_md5)) ||
				// CTL_FIND_SUBJECT_PARA: its size, the use, and the subject with its type.
				(type == find_subject_of && find_subject(call, *list, call.load<uint32_t>(call[4] + 2 * width), call.load_pointer(call[4] + 3 * width)));
			if (match) {
				call.ret(contexts->create(call, lists[next], call[0]));
				return;
			}
		}
		call.fail(error_not_found, 0);
	});
}

}

std::optional<std::pair<size_t, size_t>> trust_list_in(std::span<const uint8_t> message)
{
	constexpr uint8_t identifier = 0x06, sequence = 0x30, set = 0x31, integer = 0x02, wrapped = 0xa0;
	static constexpr uint8_t signed_data[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02}, trust_list[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x01};
	size_t at = 0;
	// Goes to the content of the next element, or behind it.
	const auto step = [&](uint8_t tag, bool over) {
		const auto element = at < message.size() ? first_element(message.subspan(at)) : DerElement();
		if (!element || element.tag != tag)
			return false;
		at += over ? element.size() : element.content;
		return true;
	};
	const auto named = [&](std::span<const uint8_t> name) {
		const auto element = at < message.size() ? first_element(message.subspan(at)) : DerElement();
		if (!element || element.tag != identifier || !std::ranges::equal(message.subspan(at + element.content, element.length), name))
			return false;
		at += element.size();
		return true;
	};
	if (!step(sequence, false) || !named(signed_data) || !step(wrapped, false) || !step(sequence, false) || !step(integer, true) || !step(set, true) || !step(sequence, false) ||
		!named(trust_list) || !step(wrapped, false))
		return std::nullopt;
	const auto list = at < message.size() ? first_element(message.subspan(at)) : DerElement();
	if (!list || list.tag != sequence || !decode_structure(trust_list_structure, Bytes(message.begin() + ptrdiff_t(at), message.begin() + ptrdiff_t(at + list.size())), 8, false))
		return std::nullopt;
	return std::pair(at, list.size());
}

std::optional<std::vector<uint8_t>> sorted_trust_list(std::span<const uint8_t> content)
{
	constexpr uint8_t sequence = 0x30, octets = 0x04, extension_list = 0xa0;
	static constexpr uint8_t sorted_name[] = {0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x01, 0x01};
	static constexpr uint32_t bucket_counts[] = {61, 127, 251, 509, 1021, 2039, 4093, 8191, 16381, 32749, 65521};
	const auto places = entry_places(content);
	const auto whole = first_element(content);
	if (places.empty())
		return std::nullopt;
	const size_t entries_begin = places.front().whole.first, entries_end = places.back().whole.first + places.back().whole.second;
	// The extensions are all that may follow the entries: a list of them inside a context tag.
	const auto wrapped = first_element(content.subspan(entries_end, whole.size() - entries_end));
	if (!wrapped || wrapped.tag != extension_list)
		return std::nullopt;
	const auto list = content.subspan(entries_end + wrapped.content, wrapped.length);
	const auto extensions = first_element(list);
	const auto first = extensions ? first_element(list.subspan(extensions.content, extensions.length)) : DerElement();
	const auto extension = first ? list.subspan(extensions.content + first.content, first.length) : std::span<const uint8_t>();
	if (extension.size() <= sizeof sorted_name || !std::ranges::equal(extension.first(sizeof sorted_name), sorted_name))
		return std::nullopt;
	const auto value = first_element(extension.subspan(sizeof sorted_name));
	if (!value || value.tag != octets || value.length < 4)
		return std::nullopt;
	const bool hashed = extension[sizeof sorted_name + value.content] & 1;
	size_t kind = 0;
	while (kind + 1 < std::size(bucket_counts) && places.size() > size_t(64) << kind)
		++kind;
	const uint32_t count = bucket_counts[kind];
	// The entry that came last is the first of its bucket.
	std::vector<std::vector<const EntryPlace *>> buckets(count);
	for (const auto &place : places) {
		uint32_t hash = 0;
		if (const auto subject = content.subspan(place.subject.first, place.subject.second); hashed)
			std::memcpy(&hash, subject.data(), std::min<size_t>(subject.size(), 4));
		else
			for (const uint8_t byte : subject)
				hash = (hash << 1 | hash >> 31) + byte;
		auto &bucket = buckets[hash % count];
		bucket.insert(bucket.begin(), &place);
	}
	const auto element = [](uint8_t tag, std::initializer_list<std::span<const uint8_t>> parts) {
		size_t size = 0;
		for (const auto part : parts)
			size += part.size();
		Bytes made{tag};
		if (size < 0x80) {
			made.push_back(uint8_t(size));
		} else {
			int bytes = 1;
			while (size >> (8 * bytes))
				++bytes;
			made.push_back(uint8_t(0x80 | bytes));
			while (bytes)
				made.push_back(uint8_t(size >> (8 * --bytes)));
		}
		for (const auto part : parts)
			made.insert(made.end(), part.begin(), part.end());
		return made;
	};
	Bytes entries;
	std::vector<uint32_t> table{hashed, count, 0};
	for (const auto &bucket : buckets) {
		table[2] = std::max(table[2], uint32_t(bucket.size()));
		table.push_back(uint32_t(entries.size()));
		for (const auto *const place : bucket)
			entries.insert(entries.end(), content.begin() + ptrdiff_t(place->whole.first), content.begin() + ptrdiff_t(place->whole.first + place->whole.second));
	}
	table.push_back(uint32_t(entries.size()));
	const auto before = content.subspan(whole.content, entries_begin - whole.content), others = list.subspan(extensions.content + first.size(), extensions.length - first.size());
	const auto assembled = [&] {
		const std::span words(reinterpret_cast<const uint8_t *>(table.data()), table.size() * 4);
		const auto own = element(sequence, {sorted_name, element(octets, {words})});
		return element(sequence, {before, entries, element(extension_list, {element(sequence, {own, others})})});
	};
	// The offsets count from the list's own beginning, whose length does not depend on them.
	const size_t shift = first_element(assembled()).content + before.size();
	for (size_t at = 3; at < table.size(); ++at)
		table[at] += uint32_t(shift);
	return assembled();
}

void register_trust_lists_api(ApiRegistry &registry, KernelContext &context)
{
	const auto contexts = std::make_shared<TrustContexts>(context);
	register_contexts(registry, context, contexts);
	register_subjects(registry, contexts);
	register_searches(registry, context, contexts);
}

}
