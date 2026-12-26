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
