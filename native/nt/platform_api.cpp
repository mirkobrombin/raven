#include <array>
#include <atomic>
#include <cstdio>
#include "access_token.h"
#include "elevation.h"
#include "hash.h"
#include "host_names.h"
#include "file_objects.h"
#include "kernel_context.h"
#include "key_containers.h"
#include "object_identifiers.h"
#include "registry.h"
#include "system_exports.h"

#ifdef RAVEN_OPENSSL
#include "certificates.h"
#include <openssl/evp.h>
#include <openssl/rsa.h>
#endif
#include <sys/random.h>
#include <sys/sysinfo.h>
#include "text.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint32_t e_fail = 0x80004005U, e_handle = 0x80070006U, e_invalidarg = 0x80070057U, e_notimpl = 0x80004001U, s_ok = 0, s_false = 1;
constexpr uint32_t class_not_registered = 0x80040154U, class_string = 0x800401f3U;

// A CryptoAPI provider or hash handle is a small integer into these tables.
struct CryptState {
	struct Key {
		std::vector<uint32_t> modulus;
		uint32_t exponent;
		size_t length;
		std::vector<uint8_t> blob;
		// The private exponent of a key pair that came in as a PRIVATEKEYBLOB, which also keeps that blob.
		std::vector<uint32_t> secret_exponent;
		std::vector<uint8_t> private_blob;
		// The ALG_ID an RSA key's blob names: CALG_RSA_SIGN or CALG_RSA_KEYX.
		uint32_t pair_algorithm = 0xa400;
		// A session key: its ALG_ID and secret, the IV and mode CryptSetKeyParam set (CBC with a zero IV and PKCS #5 padding until
		// then), and the IV a message reached between calls that are not final. A stream cipher keeps its state between calls.
		uint32_t algorithm = 0;
		std::vector<uint8_t> secret, iv, chained;
		uint32_t mode = 1, mode_bits = 8;
#ifdef RAVEN_OPENSSL
		std::shared_ptr<EVP_CIPHER_CTX> stream;
#endif
	};
	// Each provider handle with the references CryptAcquireContext and CryptContextAddRef took on it.
	std::map<uint64_t, uint32_t> providers;
	std::map<uint64_t, std::unique_ptr<Digest>> hashes;
	// The values CryptSetHashParam gave hashes in place of what their data computes.
	std::map<uint64_t, std::vector<uint8_t>> hash_values;
	std::map<uint64_t, Key> keys;
	// The provider each hash was made from, and the key pair a provider holds for signing (2) and for exchange (1); the pair stays
	// with the provider after the handle the import gave is destroyed.
	std::map<uint64_t, uint64_t> hash_provider;
	std::map<uint64_t, uint32_t> hash_algorithm;
	std::map<std::pair<uint64_t, uint32_t>, Key> user_keys;
	// The container of each provider that opened one.
	KeyContainers containers;
	std::map<uint64_t, KeyContainer> container_of;
	// Where each provider's enumerations of algorithms and of containers have got to.
	std::map<uint64_t, size_t> enumeration, container_enumeration;
	uint64_t next = 0x1000;

	explicit CryptState(NativeRegistry &hive) : containers(hive) {}

	void keep_pair(uint64_t provider, uint32_t use, const Key &key)
	{
		user_keys[{provider, use}] = key;
		if (const auto named = container_of.find(provider); named != container_of.end())
			containers.keep(named->second, use, key.private_blob);
	}
};

// The session key algorithms the AES provider has: the length of their secret in bytes when it is fixed (zero takes it from the flags or
// the default), the default, and their block in bytes (zero for a stream cipher).
struct SessionAlgorithm {
	uint32_t id;
	size_t fixed, fallback, block;
};

const SessionAlgorithm *session_algorithm(uint32_t id)
{
	static constexpr SessionAlgorithm algorithms[] = {{0x660e, 16, 16, 16}, {0x660f, 24, 24, 16}, {0x6610, 32, 32, 16}, {0x6611, 0, 16, 16},
		{0x6603, 24, 24, 8}, {0x6609, 16, 16, 8}, {0x6601, 8, 8, 8}, {0x6801, 0, 16, 0}};
	for (const auto &algorithm : algorithms)
		if (algorithm.id == id)
			return &algorithm;
	return nullptr;
}

// The length in bytes of a new session key, from the bits the high word of the caller's flags asks for; zero when it cannot be that long.
size_t session_key_length(const SessionAlgorithm &algorithm, uint32_t flags)
{
	const size_t bits = flags >> 16, length = algorithm.fixed ? algorithm.fixed : bits ? bits / 8 : algorithm.fallback;
	const bool wrong = (algorithm.fixed && bits && bits / 8 != algorithm.fixed) || (algorithm.block == 16 && length != 16 && length != 24 && length != 32);
	return wrong || length < 5 || length > 256 || bits % 8 ? 0 : length;
}

// The algorithm a session key is of: AES of no given length is that of the length it got.
uint32_t session_key_algorithm(const SessionAlgorithm &algorithm, size_t length)
{
	return algorithm.id == 0x6611 ? (length == 16 ? 0x660e : length == 24 ? 0x660f : 0x6610) : algorithm.id;
}

// The secret CryptDeriveKey takes from a hash value: its first bytes, or, for AES and triple DES from a hash older than SHA-2 and where
// the value is too short, those of the hashes of two blocks the value is mixed into.
std::vector<uint8_t> derived_secret(const SessionAlgorithm &algorithm, size_t length, std::vector<uint8_t> value, uint32_t hash)
{
	const bool strong = hash == 0x800c || hash == 0x800d || hash == 0x800e, long_key = algorithm.block == 16 || algorithm.id == 0x6603 || algorithm.id == 0x6609;
	if ((long_key && !strong) || value.size() < length) {
		std::vector<uint8_t> mixed;
		for (const uint8_t pad : {uint8_t(0x36), uint8_t(0x5c)}) {
			std::vector<uint8_t> block(64, pad);
			for (size_t at = 0; at < std::min(block.size(), value.size()); ++at)
				block[at] ^= value[at];
			const auto digest = make_digest(hash);
			digest->update(block);
			const auto half = digest->finish();
			mixed.insert(mixed.end(), half.begin(), half.end());
		}
		value = std::move(mixed);
	}
	value.resize(std::min(value.size(), length));
	return value;
}

#ifdef RAVEN_OPENSSL
// The OpenSSL cipher for a session key in its mode: CBC, ECB or CFB with the feedback width KP_MODE_BITS gives; OFB is not offered.
const EVP_CIPHER *session_cipher(const CryptState::Key &key)
{
	const auto *algorithm = session_algorithm(key.algorithm);
	if (!algorithm)
		return nullptr;
	if (!algorithm->block)
		return EVP_rc4();
	const char *mode = key.mode == 2 ? "ECB" : key.mode == 4 ? (key.mode_bits == 8 ? "CFB8" : "CFB") : key.mode == 1 ? "CBC" : nullptr;
	if (!mode)
		return nullptr;
	std::string name;
	if (algorithm->block == 16)
		name = "AES-" + std::to_string(key.secret.size() * 8) + "-" + mode;
	else if (key.secret.size() == 8)
		name = std::string("DES-") + mode;
	else
		name = std::string(key.secret.size() == 16 ? "DES-EDE-" : "DES-EDE3-") + mode;
	return EVP_get_cipherbyname(name.c_str());
}
#endif

// Runs data through a session key in one direction. A block mode starts from the IV the last call that was not final left, and a final
// call pads (or strips the padding) as PKCS #5 says and goes back to the key's own IV; a stream cipher carries on where it was.
std::optional<std::vector<uint8_t>> session_crypt(CryptState::Key &key, std::span<const uint8_t> data, bool final, bool encrypt)
{
#ifndef RAVEN_OPENSSL
	// Without OpenSSL there is no cipher to run a session key through.
	return std::nullopt;
#else
	const auto *cipher = session_cipher(key);
	if (!cipher)
		return std::nullopt;
	const size_t block = session_algorithm(key.algorithm)->block;
	if (!block) {
		if (!key.stream) {
			key.stream.reset(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
			EVP_CIPHER_CTX_set_key_length(key.stream.get(), 0);
			if (!EVP_CipherInit_ex(key.stream.get(), cipher, nullptr, nullptr, nullptr, encrypt) ||
				!EVP_CIPHER_CTX_set_key_length(key.stream.get(), int(key.secret.size())) ||
				!EVP_CipherInit_ex(key.stream.get(), nullptr, nullptr, key.secret.data(), nullptr, encrypt))
				return std::nullopt;
		}
		std::vector<uint8_t> out(data.size());
		int written = 0;
		if (!EVP_CipherUpdate(key.stream.get(), out.data(), &written, data.data(), int(data.size())))
			return std::nullopt;
		if (final)
			key.stream.reset();
		return out;
	}
	const bool padded = final && key.mode != 4;
	if (!padded && key.mode != 4 && data.size() % block)
		return std::nullopt;
	std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
	auto iv = key.chained.empty() ? key.iv : key.chained;
	iv.resize(block);
	if (!EVP_CipherInit_ex(context.get(), cipher, nullptr, key.secret.data(), key.mode == 2 ? nullptr : iv.data(), encrypt))
		return std::nullopt;
	EVP_CIPHER_CTX_set_padding(context.get(), padded);
	std::vector<uint8_t> out(data.size() + block);
	int written = 0, last = 0;
	if (!EVP_CipherUpdate(context.get(), out.data(), &written, data.data(), int(data.size())) ||
		!EVP_CipherFinal_ex(context.get(), out.data() + written, &last))
		return std::nullopt;
	out.resize(size_t(written + last));
	if (final) {
		key.chained.clear();
	} else if (key.mode == 1 && data.size() >= block) {
		const auto &cipher_text = encrypt ? std::span<const uint8_t>(out) : data;
		key.chained.assign(cipher_text.end() - std::ptrdiff_t(block), cipher_text.end());
	}
	return out;
#endif
}

// RSA for CryptImportKey, CryptVerifySignature and CryptSignHash. Numbers are little-endian 32-bit words; s^e mod n with the public
// exponent or the private one needs only multiplication and a shift-and-subtract remainder.
using Words = std::vector<uint32_t>;

Words words_from_bytes(std::span<const uint8_t> little_endian)
{
	Words value((little_endian.size() + 3) / 4);
	for (size_t at = 0; at < little_endian.size(); ++at)
		value[at / 4] |= uint32_t(little_endian[at]) << (at % 4 * 8);
	return value;
}

// The modulus and public exponent of a DER RSAPublicKey (a sequence of two integers), big-endian without leading zero bytes; nothing
// when the bytes are not one.
static std::optional<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> rsa_public_key(std::span<const uint8_t> der)
{
	size_t at = 0;
	// The contents of the element of a tag at the position, which then moves past it.
	const auto element = [&](uint8_t tag) -> std::optional<std::span<const uint8_t>> {
		if (at + 2 > der.size() || der[at] != tag)
			return std::nullopt;
		size_t length = der[at + 1];
		at += 2;
		if (length & 0x80) {
			const size_t count = length & 0x7f;
			if (!count || count > 4 || at + count > der.size())
				return std::nullopt;
			length = 0;
			for (size_t index = 0; index < count; ++index)
				length = length << 8 | der[at++];
		}
		if (length > der.size() - at)
			return std::nullopt;
		const auto contents = der.subspan(at, length);
		at += length;
		return contents;
	};
	const auto sequence = element(0x30);
	if (!sequence)
		return std::nullopt;
	der = *sequence;
	at = 0;
	const auto modulus = element(2), exponent = element(2);
	if (!modulus || !exponent)
		return std::nullopt;
	const auto trimmed = [](std::span<const uint8_t> value) {
		while (!value.empty() && !value.front())
			value = value.subspan(1);
		return std::vector<uint8_t>(value.begin(), value.end());
	};
	auto pair = std::pair(trimmed(*modulus), trimmed(*exponent));
	if (pair.first.empty() || pair.second.empty())
		return std::nullopt;
	return pair;
}

// The remainder of value by modulus, one bit of the quotient at a time.
Words remainder(const Words &value, const Words &modulus)
{
	size_t bits = modulus.size() * 32;
	while (bits && !(modulus[(bits - 1) / 32] >> ((bits - 1) % 32) & 1))
		--bits;
	Words rest(modulus.size() + 1);
	const auto less = [&](const Words &left) {
		for (size_t at = left.size(); at-- > 0;) {
			const uint32_t right = at < modulus.size() ? modulus[at] : 0;
			if (left[at] != right)
				return left[at] < right;
		}
		return false;
	};
	for (size_t bit = value.size() * 32; bit-- > 0;) {
		uint32_t carry = value[bit / 32] >> (bit % 32) & 1;
		for (auto &word : rest) {
			const uint32_t next = word >> 31;
			word = word << 1 | carry;
			carry = next;
		}
		if (!less(rest)) {
			uint64_t borrow = 0;
			for (size_t at = 0; at < rest.size(); ++at) {
				const uint64_t difference = uint64_t(rest[at]) - (at < modulus.size() ? modulus[at] : 0) - borrow;
				rest[at] = uint32_t(difference);
				borrow = difference >> 63;
			}
		}
	}
	rest.resize(modulus.size());
	return rest;
}

Words multiply_mod(const Words &left, const Words &right, const Words &modulus)
{
	Words product(left.size() + right.size());
	for (size_t i = 0; i < left.size(); ++i) {
		uint64_t carry = 0;
		for (size_t j = 0; j < right.size(); ++j) {
			const uint64_t sum = uint64_t(left[i]) * right[j] + product[i + j] + carry;
			product[i + j] = uint32_t(sum);
			carry = sum >> 32;
		}
		product[i + right.size()] = uint32_t(carry);
	}
	return remainder(product, modulus);
}

Words power_mod(const Words &base, uint32_t exponent, const Words &modulus)
{
	Words result(modulus.size());
	result[0] = 1;
	result = remainder(result, modulus);
	for (int bit = 31; bit >= 0; --bit) {
		result = multiply_mod(result, result, modulus);
		if (exponent >> bit & 1)
			result = multiply_mod(result, base, modulus);
	}
	return result;
}

Words power_mod(const Words &base, const Words &exponent, const Words &modulus)
{
	Words result(modulus.size());
	result[0] = 1;
	result = remainder(result, modulus);
	const Words reduced = remainder(base, modulus);
	size_t bits = exponent.size() * 32;
	while (bits && !(exponent[(bits - 1) / 32] >> ((bits - 1) % 32) & 1))
		--bits;
	for (size_t bit = bits; bit-- > 0;) {
		result = multiply_mod(result, result, modulus);
		if (exponent[bit / 32] >> (bit % 32) & 1)
			result = multiply_mod(result, reduced, modulus);
	}
	return result;
}

// PUBLICKEYBLOB of an RSA key: BLOBHEADER (type 6, version, algorithm), RSAPUBKEY ("RSA1", bit length, exponent), then the modulus,
// least significant byte first. A PRIVATEKEYBLOB (type 7, "RSA2") goes on with the two primes, their exponents and coefficient,
// and the private exponent.
std::optional<CryptState::Key> rsa_key(const std::vector<uint8_t> &blob)
{
	if (blob.size() < 20)
		return std::nullopt;
	uint32_t magic = 0, bits = 0, exponent = 0;
	std::memcpy(&magic, blob.data() + 8, 4);
	std::memcpy(&bits, blob.data() + 12, 4);
	std::memcpy(&exponent, blob.data() + 16, 4);
	const bool pair = blob[0] == 7 && magic == 0x32415352U;
	const size_t length = bits / 8, half = bits / 16;
	if (!(pair || (blob[0] == 6 && magic == 0x31415352U)) || !bits || bits % 16 || blob.size() < 20 + length + (pair ? 5 * half + length : 0) || !exponent)
		return std::nullopt;
	CryptState::Key key{};
	key.modulus = words_from_bytes(std::span(blob).subspan(20, length));
	key.exponent = exponent;
	key.length = length;
	key.blob.assign(blob.begin(), blob.begin() + 20 + length);
	std::memcpy(&key.pair_algorithm, blob.data() + 4, 4);
	if (key.pair_algorithm != 0x2400)
		key.pair_algorithm = 0xa400;
	if (pair) {
		key.blob[0] = 6;
		key.blob[11] = '1';
		key.secret_exponent = words_from_bytes(std::span(blob).subspan(20 + length + 5 * half, length));
		key.private_blob.assign(blob.begin(), blob.begin() + 20 + length + 5 * half + length);
	}
	return key;
}

// MGF1 with SHA-1 over the seed, laid over the bytes (PKCS #1).
void mask_bytes(std::span<const uint8_t> seed, std::span<uint8_t> bytes)
{
	std::vector<uint8_t> block;
	for (size_t at = 0; at < bytes.size(); ++at) {
		if (at % 20 == 0) {
			const uint32_t count = uint32_t(at / 20);
			const uint8_t counter[]{uint8_t(count >> 24), uint8_t(count >> 16), uint8_t(count >> 8), uint8_t(count)};
			const auto digest = make_digest(0x8004);
			digest->update(seed);
			digest->update(counter);
			block = digest->finish();
		}
		bytes[at] ^= block[at % 20];
	}
}

std::vector<uint8_t> number_bytes(const Words &words, size_t length)
{
	std::vector<uint8_t> bytes(length);
	for (size_t at = 0; at < length; ++at)
		bytes[at] = uint8_t(words[at / 4] >> (at % 4 * 8));
	return bytes;
}

// Encrypts for the owner of an RSA key, least significant byte first as CryptoAPI keeps it: in a block of 00 02, nonzero random bytes, 00
// and the data or, with OAEP, of 00, a masked seed and the masked digest of an empty label, zeros, 01 and the data.
std::optional<std::vector<uint8_t>> rsa_seal(const CryptState::Key &key, std::span<const uint8_t> data, bool oaep)
{
	const size_t length = key.length;
	if (data.size() + (oaep ? 42 : 11) > length)
		return std::nullopt;
	std::vector<uint8_t> encoded(length, 0);
	std::copy(data.begin(), data.end(), encoded.end() - std::ptrdiff_t(data.size()));
	const auto random = [](std::span<uint8_t> bytes) { return ::getrandom(bytes.data(), bytes.size(), 0) == ssize_t(bytes.size()); };
	if (oaep) {
		const auto label = make_digest(0x8004)->finish();
		const auto seed = std::span(encoded).subspan(1, 20), rest = std::span(encoded).subspan(21);
		std::copy(label.begin(), label.end(), rest.begin());
		encoded[length - data.size() - 1] = 1;
		if (!random(seed))
			return std::nullopt;
		mask_bytes(seed, rest);
		mask_bytes(rest, seed);
	} else {
		encoded[1] = 2;
		for (size_t at = 2; at < length - data.size() - 1; ++at)
			do
				if (!random(std::span(encoded).subspan(at, 1)))
					return std::nullopt;
			while (!encoded[at]);
	}
	std::reverse(encoded.begin(), encoded.end());
	return number_bytes(power_mod(words_from_bytes(encoded), key.exponent, key.modulus), length);
}

// The data out of such a block with the private key of the pair.
std::optional<std::vector<uint8_t>> rsa_open(const CryptState::Key &key, std::span<const uint8_t> sealed, bool oaep)
{
	if (key.secret_exponent.empty() || sealed.size() != key.length || key.length < 42)
		return std::nullopt;
	auto encoded = number_bytes(power_mod(words_from_bytes(sealed), key.secret_exponent, key.modulus), key.length);
	std::reverse(encoded.begin(), encoded.end());
	size_t at = 2;
	bool valid = encoded[0] == 0;
	if (oaep) {
		const auto label = make_digest(0x8004)->finish();
		const auto seed = std::span(encoded).subspan(1, 20), rest = std::span(encoded).subspan(21);
		mask_bytes(rest, seed);
		mask_bytes(seed, rest);
		valid = valid && std::equal(label.begin(), label.end(), rest.begin());
		for (at = 41; at < encoded.size() && !encoded[at];)
			++at;
		valid = valid && at < encoded.size() && encoded[at] == 1;
	} else {
		valid = valid && encoded[1] == 2;
		while (at < encoded.size() && encoded[at])
			++at;
		valid = valid && at >= 10 && at < encoded.size();
	}
	if (!valid)
		return std::nullopt;
	return std::vector<uint8_t>(encoded.begin() + std::ptrdiff_t(at + 1), encoded.end());
}

// The DER prefix of a PKCS #1 DigestInfo for a digest of each length: MD5, SHA-1, SHA-256, SHA-384 and SHA-512.
std::vector<uint8_t> digest_info(size_t size)
{
	switch (size) {
	case 16: return {0x30, 0x20, 0x30, 0x0c, 0x06, 0x08, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x05, 0x05, 0x00, 0x04, 0x10};
	case 20: return {0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14};
	case 32: return {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
	case 48: return {0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30};
	case 64: return {0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40};
	default: return {};
	}
}


// COM per thread: how often it was initialized and in which apartment, single-threaded or the multithreaded one.
struct ComState {
	struct Thread {
		int count = 0;
		bool multithreaded = false;
		uint64_t apartment = 0;
	};
	std::map<uint64_t, Thread> threads;
	uint64_t main_sta = 0;
	int mta_threads = 0;
	// The IInitializeSpy objects each thread registered, in order, with their cookies. A registration outlives the thread's
	// initialization, so it is kept apart from it.
	struct Spy {
		uint64_t cookie;
		uint64_t object;
	};
	std::map<uint64_t, std::vector<Spy>> spies;
	uint64_t last_cookie = 0;
	// Apartments have a number once a program asks for it. The objects that wait for the end of one are told with that number.
	uint64_t last_apartment = 0, mta_apartment = 0;
	struct Shutdown {
		uint64_t cookie, object, apartment;
	};
	std::vector<Shutdown> shutdowns;
	std::set<uint64_t> mta_uses;
	// The number of the apartment a thread is in, the multithreaded one when it joined none while that lasts; 0 for none.
	uint64_t apartment(uint64_t thread)
	{
		const auto found = threads.find(thread);
		const bool joined = found != threads.end() && found->second.count;
		if (!joined && !mta_threads)
			return 0;
		auto &number = joined && !found->second.multithreaded ? found->second.apartment : mta_apartment;
		return number ? number : number = ++last_apartment;
	}
};

}

// A list of strings a Windows Runtime function hands out: an array of string handles from CoTaskMemAlloc, each string a copy the caller
// deletes, and their count.
// A Windows Runtime string the system owns, in the layout programs built with C++/WinRT or windows-rs share with it: flags, length, two
// unused words and the pointer to the characters, then the reference count, then the characters and their terminator, in one block of
// the process heap, so such a program may count and free it as it does its own. 0 when there is no memory.
static uint64_t new_hstring(ApiCall &call, KernelContext &context, std::span<const uint8_t> text)
{
	const size_t width = call.pointer_width(), head = 16 + width + 4;
	const auto block = context.allocator.allocate(head + text.size() + 2, false);
	if (!block)
		return 0;
	std::vector<uint8_t> image(head + text.size() + 2);
	const uint32_t length = uint32_t(text.size() / 2), count = 1;
	const uint64_t characters = block + head;
	std::memcpy(image.data() + 4, &length, 4);
	std::memcpy(image.data() + 16, &characters, width);
	std::memcpy(image.data() + 16 + width, &count, 4);
	std::memcpy(image.data() + head, text.data(), text.size());
	call.write(block, image);
	return block;
}

static bool hand_out_strings(ApiCall &call, KernelContext &context, const std::vector<std::u16string> &texts, uint64_t count, uint64_t out)
{
	const size_t width = call.pointer_width();
	if (!out)
		return true;
	call.store<uint32_t>(count, uint32_t(texts.size()));
	call.store_pointer(out, 0);
	if (texts.empty())
		return true;
	const auto array = context.allocator.allocate(texts.size() * width, false);
	if (!array)
		return false;
	for (size_t index = 0; index < texts.size(); ++index) {
		const auto &value = texts[index];
		const auto block = new_hstring(call, context, std::span(reinterpret_cast<const uint8_t *>(value.data()), value.size() * 2));
		if (!block)
			return false;
		call.store_pointer(array + index * width, block);
	}
	call.store_pointer(out, array);
	return true;
}

void register_platform_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	// System file protection: the system's own libraries in the system directories are protected, as Windows protects them, and
	// installers leave them alone; the runtime serves them whatever file is there.
	registry.add("SfcIsFileProtected", 2, [](ApiCall &call) {
		std::u16string path = call[1] ? call.wide(call[1]) : u"";
		for (auto &character : path)
			character = character == u'/' ? u'\\' : character >= u'A' && character <= u'Z' ? char16_t(character + 32) : character;
		const auto split = path.find_last_of(u'\\');
		const auto folder = split == path.npos ? std::u16string() : path.substr(0, split);
		std::string name;
		for (const auto character : path.substr(split == path.npos ? 0 : split + 1))
			name.push_back(character < 0x80 ? char(character) : '?');
		const bool system = folder.ends_with(u"\\windows\\system32") || folder.ends_with(u"\\windows\\syswow64");
		const auto names = system_library_names();
		const bool protected_file = system && std::find(names.begin(), names.end(), name) != names.end();
		if (!protected_file)
			call.set_last_error(2);
		call.ret(protected_file ? 1 : 0);
	});
	registry.add("SfcGetNextProtectedFile", 2, [](ApiCall &call) { call.fail(259, 0); });
	// Catalogs of signatures go to the catalog database, which the runtime does not keep: their files are trusted by their own signatures.
	registry.add("SfpInstallCatalog", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("SfpDeleteCatalog", 1, [](ApiCall &call) { call.ret(0); });
	// DirectSound where the runtime has no sound device to give: Windows without an audio device answers so, and programs go on silent.
	// The 32-bit runtime's own DirectSound answers its entry points before these do.
	constexpr uint32_t no_driver = 0x88780078U;
	for (const auto *name : {"DirectSoundCreate", "DirectSoundCreate8", "DirectSoundCaptureCreate", "DirectSoundCaptureCreate8"})
		registry.add(name, 3, [](ApiCall &call) {
			if (call[1])
				call.store_pointer(call[1], 0);
			call.ret(no_driver);
		});
	for (const auto *name : {"DirectSoundEnumerateA", "DirectSoundEnumerateW", "DirectSoundCaptureEnumerateA", "DirectSoundCaptureEnumerateW"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(0); });
	registry.add("DirectSoundFullDuplexCreate", 10, [](ApiCall &call) {
		for (const size_t index : {6, 7, 8})
			if (call[index])
				call.store_pointer(call[index], 0);
		call.ret(no_driver);
	});
	registry.add("GetDeviceID", 2, [](ApiCall &call) { call.ret(no_driver); });
	// System Restore is off, as on a Windows installation without restore points: the status says the service is disabled.
	for (const auto *name : {"SRSetRestorePointA", "SRSetRestorePointW", "SRSetRestorePoint"})
		registry.add(name, 2, [](ApiCall &call) {
			constexpr uint32_t service_disabled = 1058;
			if (call[1]) {
				call.store<uint32_t>(call[1], service_disabled);
				call.store<uint64_t>(call[1] + 4, 0);
			}
			call.set_last_error(service_disabled);
			call.ret(0);
		});
	// uxtheme: the visual styles are the window manager's (desktop/theme.cpp), and buffered painting is the desktop's
	// (desktop/buffered_paint.cpp); a program whose animation is refused draws its last picture at once.
	registry.add("EnableTheming", 1, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("BeginBufferedAnimation", 8, [](ApiCall &call) { call.ret(0); });
	registry.add("EndBufferedAnimation", 2, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("BufferedPaintStopAllAnimations", 1, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("BufferedPaintRenderAnimation", 2, [](ApiCall &call) { call.ret(0); });

	// dwmapi: attributes and the frame extended into the client area are the desktop's (window_manager.cpp).
	// Composition is always on since Windows 8.
	registry.add("DwmIsCompositionEnabled", 1, [](ApiCall &call) {
		call.store<uint32_t>(call[0], 1);
		call.ret(s_ok);
	});
	// A hint that a window shows content WPF's renderer draws: the compositor here needs none, and WPF ignores the answer.
	registry.add("DwmAttachMilContent", 1, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("DwmDetachMilContent", 1, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("DwmFlush", 0, [](ApiCall &call) { call.ret(s_ok); });
	// The colorization color is the accent, 0xAARRGGBB: Windows 11's default blue at the alpha it reports, blended with the frame.
	registry.add("DwmGetColorizationColor", 2, [](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint32_t>(call[0], 0xc40078d4U);
		call.store<uint32_t>(call[1], 0);
		call.ret(s_ok);
	});
	// GdiEntry13 is DdQueryDisplaySettingsUniqueness: a count the display driver raises on each mode change, which the Direct3D 9
	// runtime compares to notice one. The display here keeps its mode, so the count stays the same.
	registry.add("GdiEntry13", 0, [](ApiCall &call) { call.ret(1); });
	registry.add("DwmInvalidateIconicBitmaps", 1, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("DwmGetCompositionTimingInfo", 2, [](ApiCall &call) { call.ret(0x80263001U); });

	register_gamepad_api(registry);
	// The gaming device an app runs on: a PC, of no known vendor and no Xbox model, both reported as zero.
	registry.add("GetGamingDeviceModelInformation", 1, [](ApiCall &call) {
		call.store<uint64_t>(call[0], 0);
		call.ret(0);
	});

	// Ghosting replaces a hung window with a frame the user can move; it is not drawn here, so turning it off changes nothing. Reasons that
	// hold back a shutdown are kept by Windows only for its shutdown screen, which this desktop does not show.
	registry.add("DisableProcessWindowsGhosting", 0, [](ApiCall &call) { call.ret(0); });
	auto shutdown_reasons = std::make_shared<std::map<uint64_t, std::u16string>>();
	registry.add("ShutdownBlockReasonCreate", 2, [shutdown_reasons](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.fail(87);
			return;
		}
		(*shutdown_reasons)[call[0]] = call.wide(call[1], 256);
		call.ret(1);
	});
	registry.add("ShutdownBlockReasonDestroy", 1, [shutdown_reasons](ApiCall &call) {
		shutdown_reasons->erase(call[0]);
		call.ret(1);
	});
	// The characters of the reason with its terminator go to the third argument, also when there is no room for them.
	registry.add("ShutdownBlockReasonQuery", 3, [shutdown_reasons](ApiCall &call) {
		const auto found = shutdown_reasons->find(call[0]);
		if (found == shutdown_reasons->end() || !call[2]) {
			call.ret(0);
			return;
		}
		const uint32_t room = call.load<uint32_t>(call[2]), needed = uint32_t(found->second.size()) + 1;
		call.store<uint32_t>(call[2], needed);
		if (call[1] && room >= needed)
			call.put_wide(call[1], found->second, needed);
		else if (call[1]) {
			call.fail(122);
			return;
		}
		call.ret(1);
	});

	// A logical palette has nothing to realize on a true colour display.
	registry.add("UnrealizeObject", 1, [](ApiCall &call) { call.ret(1); });

	// A clipboard listener is told when the clipboard changes; registering one succeeds, and a window not registered cannot be removed.
	// A system library Raven serves from the host has no COM classes of its own to hand out, as Windows answers for one it does not know.
	registry.add("DllGetClassObject", 3, [](ApiCall &call) {
		if (call[2])
			call.store_pointer(call[2], 0);
		call.ret(0x80040111U);
	});
	registry.add("DllCanUnloadNow", 0, [](ApiCall &call) { call.ret(1); });

	// The shell's desktop window belongs to Explorer, which does not run here; Windows answers no window without a shell. A program that
	// is a shell itself names its window, once.
	auto shell_window = std::make_shared<uint64_t>(0);
	registry.add("GetShellWindow", 0, [shell_window](ApiCall &call) { call.ret(*shell_window); });
	for (const bool with_list : {false, true})
		registry.add(with_list ? "SetShellWindowEx" : "SetShellWindow", with_list ? 2 : 1, [shell_window](ApiCall &call) {
			if (*shell_window) {
				call.fail(5);
				return;
			}
			*shell_window = call[0];
			call.ret(1);
		});
	// The window composition attributes (blur and accent effects behind a window) are accepted and drawn as an ordinary frame.
	registry.add("SetWindowCompositionAttribute", 2, [](ApiCall &call) { call.ret(1); });
	// PERFORMANCE_INFORMATION from the host's memory figures, in pages, with this process's handles and the host's process and thread counts.
	for (const char *name : {"K32GetPerformanceInfo", "GetPerformanceInfo"})
		registry.add(name, 2, [](ApiCall &call) {
			const size_t width = call.pointer_width(), size = width == 8 ? 104 : 56;
			if (!call[0] || call.u32(1) < size) {
				call.fail(24, 0);
				return;
			}
			struct sysinfo info {};
			sysinfo(&info);
			const uint64_t unit = info.mem_unit ? info.mem_unit : 1, page = 4096;
			const uint64_t total = info.totalram * unit / page, available = (info.freeram + info.bufferram) * unit / page;
			const uint64_t commit = total - available, limit = total + info.totalswap * unit / page;
			std::vector<uint8_t> bytes(size, 0);
			size_t at = 0;
			const auto put = [&](uint64_t value, size_t field) {
				std::memcpy(bytes.data() + at, &value, field);
				at += field;
			};
			put(size, 4);
			at = width == 8 ? 8 : 4;
			for (const uint64_t value : {commit, limit, commit, total, available, info.bufferram * unit / page, uint64_t(0), uint64_t(0), uint64_t(0), page})
				put(value, width);
			put(256, 4);
			put(info.procs, 4);
			put(info.procs * 4u, 4);
			call.write(call[0], bytes);
			call.ret(1);
		});

	// mpr, the network provider router: the machine has no network drives or shares, so an enumeration of the connected, remembered
	// or browsable resources opens and finds nothing, and a drive or path has no remote connection. Each function returns its error and
	// also sets it as the last error, which callers that read GetLastError take.
	const auto network_error = [](ApiCall &call, uint32_t error) { call.fail(error, error); };
	for (const char *name : {"WNetOpenEnumW", "WNetOpenEnumA"})
		registry.add(name, 5, [&context, network_error](ApiCall &call) {
			const uint32_t scope = call.u32(0);
			if (!call[4] || scope < 1 || scope > 5) {
				network_error(call, 87);
				return;
			}
			const auto made = context.objects.add_object(std::make_shared<FindObject>());
			if (made.status) {
				network_error(call, 8);
				return;
			}
			call.store_pointer(call[4], made.value);
			call.set_last_error(0);
			call.ret(0);
		});
	for (const char *name : {"WNetEnumResourceW", "WNetEnumResourceA"})
		registry.add(name, 4, [&context, network_error](ApiCall &call) {
			if (!context.objects.object_as<FindObject>(call[0])) {
				network_error(call, 6);
				return;
			}
			if (call[1])
				call.store<uint32_t>(call[1], 0);
			network_error(call, 259);
		});
	registry.add("WNetCloseEnum", 1, [&context, network_error](ApiCall &call) {
		if (!context.objects.object_as<FindObject>(call[0]) || context.objects.close(call[0])) {
			network_error(call, 6);
			return;
		}
		call.set_last_error(0);
		call.ret(0);
	});
	for (const char *name : {"WNetGetConnectionW", "WNetGetConnectionA"})
		registry.add(name, 3, [](ApiCall &call) { call.ret(2250); });
	for (const char *name : {"WNetGetUniversalNameW", "WNetGetUniversalNameA"})
		registry.add(name, 4, [](ApiCall &call) { call.ret(2250); });

	// loadperf, what lodctr and unlodctr run on: the names and help texts of a service's performance counters. No counters are kept
	// here, so adding and removing them succeeds and changes nothing.
	for (const char *name : {"LoadPerfCounterTextStringsA", "LoadPerfCounterTextStringsW", "UnloadPerfCounterTextStringsA", "UnloadPerfCounterTextStringsW"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(0); });
	for (const char *name : {"InstallPerfDllA", "InstallPerfDllW"})
		registry.add(name, 3, [](ApiCall &call) { call.ret(0); });

	// imm32: there is no input method, so contexts do not exist and composition calls fail.
	registry.add("ImmGetContext", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmReleaseContext", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("ImmCreateContext", 0, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmDestroyContext", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmAssociateContext", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmAssociateContextEx", 3, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmGetDefaultIMEWnd", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmIsIME", 1, [](ApiCall &call) { call.ret(0); });
	// Turning input methods off, for a thread or the legacy ones of the process, succeeds: there are none to turn off.
	registry.add("ImmDisableIME", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("ImmDisableLegacyIME", 0, [](ApiCall &call) { call.ret(1); });
	registry.add("ImmGetCompositionStringW", 4, [](ApiCall &call) { call.ret(uint32_t(-1)); });
	registry.add("ImmSetCompositionStringW", 6, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmSetCompositionWindow", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmSetCompositionFontW", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmSetCandidateWindow", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmNotifyIME", 4, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmEscapeW", 4, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmGetOpenStatus", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmSetOpenStatus", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmGetConversionStatus", 3, [](ApiCall &call) { call.ret(0); });

	// Network and certificate services: no network is reported, and certificates are found nowhere else than where crypt32 keeps them.
	registry.add("IsNetworkAlive", 1, [](ApiCall &call) {
		if (call[0]) call.store<uint32_t>(call[0], 0);
		call.ret(0);
	});
	registry.add("IsDestinationReachableW", 2, [](ApiCall &call) { call.ret(0); });

	// The Restart Manager, which installers ask which processes hold the files they replace: sessions are kept with their keys, and no
	// process is reported holding a registered file, so there is nothing to shut down or restart. The functions answer with error codes.
	struct RestartSessions {
		std::mutex lock;
		uint32_t next = 0;
		std::map<uint32_t, std::u16string> keys;
	};
	auto sessions = std::make_shared<RestartSessions>();
	const auto known = [sessions](uint32_t handle) {
		std::lock_guard guard(sessions->lock);
		return sessions->keys.contains(handle);
	};
	registry.add("RmStartSession", 3, [sessions](ApiCall &call) {
		if (!call[0] || !call[2]) {
			call.ret(87);
			return;
		}
		uint8_t random[16];
		if (getrandom(random, sizeof random, 0) != sizeof random) {
			call.ret(29);
			return;
		}
		std::u16string key;
		for (const auto byte : random)
			for (const int shift : {4, 0})
				key += u"0123456789abcdef"[(byte >> shift) & 15];
		std::lock_guard guard(sessions->lock);
		const uint32_t handle = sessions->next++;
		sessions->keys[handle] = key;
		call.store<uint32_t>(call[0], handle);
		call.put_wide(call[2], key, key.size() + 1);
		call.ret(0);
	});
	registry.add("RmJoinSession", 2, [sessions](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(87);
			return;
		}
		const auto key = call.wide(call[1], 33);
		std::lock_guard guard(sessions->lock);
		if (std::none_of(sessions->keys.begin(), sessions->keys.end(), [&](const auto &item) { return item.second == key; })) {
			call.ret(87);
			return;
		}
		const uint32_t handle = sessions->next++;
		sessions->keys[handle] = key;
		call.store<uint32_t>(call[0], handle);
		call.ret(0);
	});
	registry.add("RmEndSession", 1, [sessions](ApiCall &call) {
		std::lock_guard guard(sessions->lock);
		call.ret(sessions->keys.erase(call.u32(0)) ? 0 : 6);
	});
	registry.add("RmGetList", 5, [known](ApiCall &call) {
		if (!known(call.u32(0))) {
			call.ret(6);
			return;
		}
		if (!call[1] || !call[2]) {
			call.ret(87);
			return;
		}
		call.store<uint32_t>(call[1], 0);
		call.store<uint32_t>(call[2], 0);
		if (call[4])
			call.store<uint32_t>(call[4], 0);
		call.ret(0);
	});
	registry.add("RmGetFilterList", 4, [known](ApiCall &call) {
		if (!known(call.u32(0))) {
			call.ret(6);
			return;
		}
		if (call[3])
			call.store<uint32_t>(call[3], 0);
		call.ret(0);
	});
	for (const auto &[name, words] : std::initializer_list<std::pair<const char *, uint32_t>>{{"RmRegisterResources", 7}, {"RmShutdown", 3},
		{"RmRestart", 3}, {"RmCancelCurrentTask", 1}, {"RmAddFilter", 5}, {"RmRemoveFilter", 4}})
		registry.add(name, words, [known](ApiCall &call) { call.ret(known(call.u32(0)) ? 0 : 6); });

#ifndef RAVEN_OPENSSL
	// wininet: URL cracking is pure text processing; with the HTTP client the WinINet layer cracks URLs in both character sets.
	registry.add("InternetCrackUrlW", 4, [](ApiCall &call) {
		const auto url = call.wide(call[0], 4096);
		const auto scheme_end = url.find(u"://");
		if (scheme_end == url.npos || !call[3]) {
			call.fail(12006);
			return;
		}
		const auto scheme = url.substr(0, scheme_end);
		const auto host_start = scheme_end + 3;
		const auto path_start = url.find_first_of(u"/?#", host_start);
		auto authority = url.substr(host_start, path_start == url.npos ? url.npos : path_start - host_start);
		std::u16string user, password;
		if (const auto at = authority.rfind(u'@'); at != authority.npos) {
			const auto credentials = authority.substr(0, at);
			authority = authority.substr(at + 1);
			const auto colon = credentials.find(u':');
			user = credentials.substr(0, colon);
			password = colon == credentials.npos ? u"" : credentials.substr(colon + 1);
		}
		uint32_t port = scheme == u"https" ? 443 : scheme == u"ftp" ? 21 : 80;
		std::u16string host = authority;
		if (const auto colon = authority.rfind(u':'); colon != authority.npos && authority.find(u']') == authority.npos) {
			host = authority.substr(0, colon);
			port = uint32_t(std::stoul(to_utf8(authority.substr(colon + 1))));
		}
		const auto rest = path_start == url.npos ? std::u16string() : url.substr(path_start);
		const auto extra_at = rest.find_first_of(u"?#");
		const auto path = rest.substr(0, extra_at);
		const auto extra = extra_at == rest.npos ? std::u16string() : rest.substr(extra_at);
		// URL_COMPONENTSW: size, scheme ptr/len, scheme id, host ptr/len, port, user ptr/len, password ptr/len, path ptr/len, extra ptr/len.
		const uint64_t components = call[3];
		const auto fill = [&](uint64_t pointer_at, uint64_t length_at, const std::u16string &value) {
			const uint64_t buffer = call.load<uint64_t>(components + pointer_at);
			const uint32_t capacity = call.load<uint32_t>(components + length_at);
			if (buffer) {
				if (capacity <= value.size()) {
					call.fail(122);
					return false;
				}
				call.put_wide(buffer, value, capacity);
			} else if (value.empty()) {
				call.store<uint64_t>(components + pointer_at, 0);
			} else {
				call.store<uint64_t>(components + pointer_at, call[0] + (url.size() - (url.size() - url.find(value))) * 2);
			}
			call.store<uint32_t>(components + length_at, uint32_t(value.size()));
			return true;
		};
		if (!fill(8, 16, scheme) || !fill(24, 32, host) || !fill(48, 56, user) || !fill(64, 72, password) || !fill(80, 88, path) || !fill(96, 104, extra))
			return;
		call.store<uint32_t>(components + 20, scheme == u"https" ? 2 : scheme == u"http" ? 3 : scheme == u"ftp" ? 1 : 0);
		call.store<uint32_t>(components + 40, port & 0xffff);
		call.ret(1);
	});
#endif

	// COM: no class registry exists, so object creation reports "class not registered".
	auto com = std::make_shared<ComState>();
	// A thread joins an apartment on its first initialization; asking for the other kind later fails with RPC_E_CHANGED_MODE.
	// Programs also read the apartment from the thread's OLE data, which TEB.ReservedForOle points at: its flags word (after two
	// pointers and the apartment id) has OLETLS_APARTMENTTHREADED (0x80), or OLETLS_MULTITHREADED with OLETLS_DISABLE_OLE1DDE (0x140).
	const auto ole_flags = [&context](ApiCall &call, uint32_t flags) {
		const size_t width = call.pointer_width();
		const uint64_t slot = context.environment.teb() + (width == 4 ? 0xf80 : 0x1758);
		uint64_t data = call.load_pointer(slot);
		if (!data) {
			data = context.allocator.allocate(0x100, true);
			if (!data)
				return;
			call.store_pointer(slot, data);
		}
		call.store<uint32_t>(data + 2 * width + 4, flags);
	};
	// Calls method `index` of a guest COM object's interface with the object and the arguments that follow it; the answer is its HRESULT.
	const auto object_method = [&context](ApiCall &call, uint64_t object, size_t index, std::initializer_list<uint64_t> rest) {
		const auto table = call.load_pointer(object);
		std::vector<uint64_t> arguments{object};
		arguments.insert(arguments.end(), rest);
		const auto result = context.call(call.load_pointer(table + index * call.pointer_width()), arguments);
		if (result.stop != NativeStop::returned)
			throw result;
		return uint32_t(result.value);
	};
	// The thread's spies hear of every CoInitializeEx and CoUninitialize it makes, in the order they were registered. A spy may
	// register or revoke spies while it is told; one revoked meanwhile is not told after that.
	const auto each_spy = [com, &context](const std::function<void(uint64_t)> &tell) {
		const uint64_t thread = context.environment.teb();
		const auto registered = com->spies.find(thread);
		if (registered == com->spies.end())
			return;
		std::vector<uint64_t> cookies;
		for (const auto &spy : registered->second)
			cookies.push_back(spy.cookie);
		for (const auto cookie : cookies) {
			const auto now = com->spies.find(thread);
			if (now == com->spies.end())
				return;
			const auto found = std::find_if(now->second.begin(), now->second.end(), [cookie](const auto &spy) { return spy.cookie == cookie; });
			if (found != now->second.end())
				tell(found->object);
		}
	};
	const auto thread_count = [com, &context] {
		const auto found = com->threads.find(context.environment.teb());
		return found == com->threads.end() ? 0U : uint32_t(found->second.count);
	};
	const auto join = [com, &context, ole_flags](ApiCall &call, bool multithreaded, bool no_dde) {
		const uint64_t thread = context.environment.teb();
		auto &state = com->threads[thread];
		if (state.count && state.multithreaded != multithreaded)
			return 0x80010106U;
		if (!state.count++) {
			state.multithreaded = multithreaded;
			if (multithreaded)
				++com->mta_threads;
			else if (!com->main_sta)
				com->main_sta = thread;
			ole_flags(call, multithreaded ? 0x140U : no_dde ? 0xc0U : 0x80U);
			return s_ok;
		}
		return s_false;
	};
	// IInitializeSpy: PreInitialize(COINIT, references) is method 3, PostInitialize(HRESULT, COINIT, references) method 4. Each
	// PostInitialize gets the HRESULT the one before it returned, and the last one's is CoInitializeEx's.
	const auto initialize = [join, each_spy, object_method, thread_count](ApiCall &call, uint32_t co_init) {
		const uint32_t before = thread_count();
		each_spy([&](uint64_t spy) { object_method(call, spy, 3, {co_init, before}); });
		uint32_t result = join(call, !(co_init & 2), co_init & 4);
		const uint32_t after = thread_count();
		each_spy([&](uint64_t spy) { result = object_method(call, spy, 4, {result, co_init, after}); });
		call.ret(result);
	};
	registry.add("CoInitialize", 1, [initialize](ApiCall &call) { initialize(call, 2); });
	registry.add("CoInitializeEx", 2, [initialize](ApiCall &call) { initialize(call, call.u32(1)); });
	registry.add("OleInitialize", 1, [initialize](ApiCall &call) { initialize(call, 2); });
	// CoInitializeSecurity sets the process's COM security once: the first call succeeds and any later one is too late, as on Windows.
	registry.add("CoInitializeSecurity", 9, [](ApiCall &call) {
		static std::atomic<bool> done{false};
		call.ret(done.exchange(true) ? 0x80010119U : s_ok);
	});
	// Interfaces are marshalled by the objects themselves within one process, so a proxy class for an interface and the
	// authentication of a proxy have nothing to change.
	registry.add("CoRegisterPSClsid", 2, [](ApiCall &call) { call.ret(call[0] && call[1] ? s_ok : 0x80070057U); });
	registry.add("CoSetProxyBlanket", 8, [](ApiCall &call) { call.ret(call[0] ? s_ok : 0x80070057U); });
	// IApartmentShutdown: OnUninitialize(UINT64 apartment) is method 3. The thread is still in the apartment while its objects are told.
	const auto end_apartment = [com, object_method](ApiCall &call, uint64_t apartment) {
		for (;;) {
			const auto next = std::find_if(com->shutdowns.begin(), com->shutdowns.end(), [apartment](const auto &one) { return one.apartment == apartment; });
			if (!apartment || next == com->shutdowns.end())
				return;
			const uint64_t object = next->object;
			com->shutdowns.erase(next);
			if (call.pointer_width() == 8)
				object_method(call, object, 3, {apartment});
			else
				object_method(call, object, 3, {uint32_t(apartment), apartment >> 32});
			object_method(call, object, 2, {});
		}
	};
	const auto leave = [com, &context, ole_flags, end_apartment](ApiCall &call) {
		const uint64_t thread = context.environment.teb();
		auto found = com->threads.find(thread);
		if (found == com->threads.end() || !found->second.count)
			return;
		if (found->second.count == 1 && (!found->second.multithreaded || com->mta_threads == 1)) {
			end_apartment(call, found->second.multithreaded ? com->mta_apartment : found->second.apartment);
			found = com->threads.find(thread);
			if (found == com->threads.end())
				return;
		}
		if (!--found->second.count) {
			if (found->second.multithreaded) {
				if (!--com->mta_threads)
					com->mta_apartment = 0;
			}
			else if (com->main_sta == thread)
				com->main_sta = 0;
			com->threads.erase(found);
			ole_flags(call, 0);
		}
	};
	// IInitializeSpy: PreUninitialize(references) is method 5, PostUninitialize(references) method 6.
	const auto uninitialize = [leave, each_spy, object_method, thread_count](ApiCall &call) {
		const uint32_t before = thread_count();
		each_spy([&](uint64_t spy) { object_method(call, spy, 5, {before}); });
		leave(call);
		const uint32_t after = thread_count();
		each_spy([&](uint64_t spy) { object_method(call, spy, 6, {after}); });
	};
	// A spy is registered through its IInitializeSpy interface, {00000034-0000-0000-C000-000000000046}: QueryInterface (method 0)
	// gives the registration its own reference, which revoking it releases (method 2). Cookies name one registration on one thread.
	registry.add("CoRegisterInitializeSpy", 2, [com, &context, object_method](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(e_invalidarg);
			return;
		}
		const uint64_t scratch = context.allocator.allocate(16 + 8, true);
		if (!scratch) {
			call.ret(0x8007000eU);
			return;
		}
		static constexpr uint8_t iid_initialize_spy[] = {0x34, 0, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
		call.write(scratch, iid_initialize_spy);
		const uint32_t result = object_method(call, call[0], 0, {scratch, scratch + 16});
		const uint64_t spy = call.load_pointer(scratch + 16);
		context.allocator.release(scratch);
		if ((result & 0x80000000U) || !spy) {
			call.ret((result & 0x80000000U) ? result : 0x80004002U);
			return;
		}
		const uint64_t cookie = ++com->last_cookie;
		com->spies[context.environment.teb()].push_back({cookie, spy});
		call.store<uint64_t>(call[1], cookie);
		call.ret(s_ok);
	});
	// The cookie is a ULARGE_INTEGER passed by value: one register from a 64-bit caller, two stack words from a 32-bit one. A cookie
	// another thread registered, or one already revoked, is not this thread's.
	registry.add("CoRevokeInitializeSpy", 2, [com, &context, object_method](ApiCall &call) {
		const uint64_t cookie = call.pointer_width() == 4 ? call.u32(0) | uint64_t(call.u32(1)) << 32 : call[0];
		const auto registered = com->spies.find(context.environment.teb());
		if (registered == com->spies.end()) {
			call.ret(e_invalidarg);
			return;
		}
		auto &spies = registered->second;
		const auto found = std::find_if(spies.begin(), spies.end(), [cookie](const auto &spy) { return spy.cookie == cookie; });
		if (found == spies.end()) {
			call.ret(e_invalidarg);
			return;
		}
		const uint64_t spy = found->object;
		spies.erase(found);
		if (spies.empty())
			com->spies.erase(registered);
		object_method(call, spy, 2, {});
		call.ret(s_ok);
	});
	// Message filters belong to single-threaded apartments; there is no filter before the first one, so the previous one is null.
	registry.add("CoRegisterMessageFilter", 2, [com, &context](ApiCall &call) {
		const auto found = com->threads.find(context.environment.teb());
		if (call[1])
			call.store_pointer(call[1], 0);
		if (found == com->threads.end() || !found->second.count || found->second.multithreaded) {
			call.ret(0x80004021U);
			return;
		}
		call.ret(s_ok);
	});
	// No activation is ever handed to a filter, so registering one succeeds and it is never consulted.
	registry.add("CoRegisterActivationFilter", 1, [](ApiCall &call) { call.ret(call[0] ? s_ok : 0x80070057U); });
	// The multithreaded apartment stays alive while a usage cookie is out, as it does while a thread is in it.
	registry.add("CoIncrementMTAUsage", 1, [com](ApiCall &call) {
		if (!call[0]) {
			call.ret(0x80070057U);
			return;
		}
		const uint64_t cookie = uint32_t(++com->last_cookie);
		com->mta_uses.insert(cookie);
		++com->mta_threads;
		call.store_pointer(call[0], cookie);
		call.ret(s_ok);
	});
	registry.add("CoDecrementMTAUsage", 1, [com, end_apartment](ApiCall &call) {
		if (!com->mta_uses.erase(call[0])) {
			call.ret(0x80070057U);
			return;
		}
		if (com->mta_threads == 1)
			end_apartment(call, com->mta_apartment);
		if (!--com->mta_threads)
			com->mta_apartment = 0;
		call.ret(s_ok);
	});
	registry.add("RoGetApartmentIdentifier", 1, [com, &context](ApiCall &call) {
		const uint64_t apartment = com->apartment(context.environment.teb());
		if (!call[0]) {
			call.ret(0x80070057U);
			return;
		}
		call.store<uint64_t>(call[0], apartment);
		call.ret(apartment ? s_ok : 0x800401f0U);
	});
	registry.add("RoRegisterForApartmentShutdown", 3, [com, &context, object_method](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2]) {
			call.ret(0x80070057U);
			return;
		}
		const uint64_t apartment = com->apartment(context.environment.teb());
		if (!apartment) {
			call.ret(0x800401f0U);
			return;
		}
		object_method(call, call[0], 1, {});
		const uint64_t cookie = uint32_t(++com->last_cookie);
		com->shutdowns.push_back({cookie, call[0], apartment});
		call.store<uint64_t>(call[1], apartment);
		call.store_pointer(call[2], cookie);
		call.ret(s_ok);
	});
	registry.add("RoUnregisterForApartmentShutdown", 1, [com, object_method](ApiCall &call) {
		const uint64_t cookie = call[0];
		const auto found = std::find_if(com->shutdowns.begin(), com->shutdowns.end(), [cookie](const auto &one) { return one.cookie == cookie; });
		if (found == com->shutdowns.end()) {
			call.ret(0x80070057U);
			return;
		}
		const uint64_t object = found->object;
		com->shutdowns.erase(found);
		object_method(call, object, 2, {});
		call.ret(s_ok);
	});
	// The lock keeps an object alive for clients in other processes. Nothing here hands an object outside the process, so its own references
	// are all that keep it, and locking or unlocking leaves it as it is.
	registry.add("CoLockObjectExternal", 3, [](ApiCall &call) { call.ret(call[0] ? s_ok : 0x80070057U); });
	// APTTYPE: STA 0, MTA 1, main STA 3. A thread that never initialized COM is in the multithreaded apartment implicitly while any
	// thread of the process holds it (qualifier APTTYPEQUALIFIER_IMPLICIT_MTA).
	registry.add("CoGetApartmentType", 2, [com, &context](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(e_invalidarg);
			return;
		}
		const uint64_t thread = context.environment.teb();
		const auto found = com->threads.find(thread);
		uint32_t type = 0, qualifier = 0;
		if (found != com->threads.end() && found->second.count) {
			type = found->second.multithreaded ? 1 : com->main_sta == thread ? 3 : 0;
		} else if (com->mta_threads) {
			type = 1;
			qualifier = 1;
		} else {
			call.store<uint32_t>(call[0], 0xffffffffU);
			call.store<uint32_t>(call[1], 0);
			call.ret(0x800401f0U);
			return;
		}
		call.store<uint32_t>(call[0], type);
		call.store<uint32_t>(call[1], qualifier);
		call.ret(s_ok);
	});
	// CoWaitForMultipleHandles(flags, timeout, count, handles, index): a wait for one handle (or, with COWAIT_WAITALL, all) that may be
	// alertable (COWAIT_ALERTABLE). S_OK with the handle's index, or RPC_S_CALLPENDING when the time runs out. The messages of a
	// single-threaded apartment are not pumped meanwhile.
	registry.add("CoWaitForMultipleHandles", 5, [&registry](ApiCall &call) {
		if (!call[3] || !call[4] || !call.u32(2) || (call.u32(0) & ~7U)) {
			call.ret(e_invalidarg);
			return;
		}
		const auto wait = registry.find("WaitForMultipleObjectsEx");
		ApiCall inner(call.process, call.environment, {call.u32(2), call[3], call.u32(0) & 1, call.u32(1), (call.u32(0) & 2) ? 1U : 0U});
		wait->second(inner);
		const uint32_t result = uint32_t(inner.result);
		if (result == 0x102) {
			call.ret(0x80010115U);
			return;
		}
		if (result == 0xffffffffU) {
			call.ret(0x80070000U | (call.last_error() & 0xffff));
			return;
		}
		// The index is the wait's own answer: the handle's position, WAIT_ABANDONED_0 plus it or WAIT_IO_COMPLETION.
		call.store<uint32_t>(call[4], result);
		call.ret(s_ok);
	});
	registry.add("CoUninitialize", 0, uninitialize);
	registry.add("OleUninitialize", 0, uninitialize);
	// The dialog a program shows when the application it calls into is busy: no other application serves its calls here, so the
	// answer is to try again at once (OLEUI_BZ_RETRYNOW).
	for (const char *name : {"OleUIBusyW", "OleUIBusyA"})
		registry.add(name, 1, [](ApiCall &call) { call.ret(118); });
	registry.add("CoCreateInstance", 5, [](ApiCall &call) {
		if (std::getenv("RAVEN_TRACE_API")) {
			const auto bytes = call.read(call[0], 16);
			std::fprintf(stderr, "com class");
			for (const auto byte : bytes) std::fprintf(stderr, " %02x", byte);
			std::fprintf(stderr, "\n");
		}
		if (call[4]) call.store_pointer(call[4], 0);
		call.ret(class_not_registered);
	});
	// A program offering its own classes to others: nobody else asks here, so the offer only needs a cookie to take back.
	registry.add("CoRegisterClassObject", 5, [](ApiCall &call) {
		static std::atomic<uint32_t> cookies{1};
		if (call[4]) call.store<uint32_t>(call[4], cookies++);
		call.ret(0);
	});
	registry.add("CoRevokeClassObject", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("CoGetClassObject", 5, [](ApiCall &call) {
		if (call[4]) call.store_pointer(call[4], 0);
		call.ret(class_not_registered);
	});
	registry.add("CLSIDFromProgID", 2, [](ApiCall &call) { call.ret(class_string); });
	// A GUID in its registry form, "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}", as the 16 bytes of the structure; nothing for any other text.
	const auto parse_guid = [](std::u16string_view text) -> std::optional<std::vector<uint8_t>> {
		static constexpr size_t digits[16][2] = {{7, 1}, {5, 1}, {3, 1}, {1, 1}, {12, 1}, {10, 1}, {17, 1}, {15, 1}, {20, 1}, {22, 1}, {25, 1}, {27, 1},
			{29, 1}, {31, 1}, {33, 1}, {35, 1}};
		if (text.size() != 38 || text[0] != u'{' || text[37] != u'}' || text[9] != u'-' || text[14] != u'-' || text[19] != u'-' || text[24] != u'-')
			return std::nullopt;
		const auto nibble = [](char16_t c) -> int {
			if (c >= u'0' && c <= u'9') return c - u'0';
			if (c >= u'a' && c <= u'f') return c - u'a' + 10;
			if (c >= u'A' && c <= u'F') return c - u'A' + 10;
			return -1;
		};
		std::vector<uint8_t> bytes(16);
		for (size_t index = 0; index < 16; ++index) {
			const int high = nibble(text[digits[index][0]]), low = nibble(text[digits[index][0] + digits[index][1]]);
			if (high < 0 || low < 0)
				return std::nullopt;
			bytes[index] = uint8_t(high << 4 | low);
		}
		return bytes;
	};
	// An empty or null text is the null class; a text that is not a GUID would be a program identifier, which no registered class answers.
	registry.add("CLSIDFromString", 2, [parse_guid](ApiCall &call) {
		const auto text = call[0] ? call.wide(call[0], 64) : std::u16string();
		if (text.empty()) {
			call.write(call[1], std::vector<uint8_t>(16));
			call.ret(0);
			return;
		}
		const auto bytes = parse_guid(text);
		if (!bytes) {
			call.write(call[1], std::vector<uint8_t>(16));
			call.ret(class_string);
			return;
		}
		call.write(call[1], *bytes);
		call.ret(0);
	});
	// A random GUID of version 4 with the RFC 4122 variant, as CoCreateGuid makes.
	registry.add("CoCreateGuid", 1, [](ApiCall &call) {
		std::vector<uint8_t> bytes(16);
		if (!call[0] || ::getrandom(bytes.data(), bytes.size(), 0) != ssize_t(bytes.size())) {
			call.ret(0x80070057U);
			return;
		}
		bytes[7] = uint8_t((bytes[7] & 0x0f) | 0x40);
		bytes[8] = uint8_t((bytes[8] & 0x3f) | 0x80);
		call.write(call[0], bytes);
		call.ret(0);
	});
	registry.add("IIDFromString", 2, [parse_guid](ApiCall &call) {
		const auto text = call[0] ? call.wide(call[0], 64) : std::u16string();
		const auto bytes = text.empty() ? std::optional(std::vector<uint8_t>(16)) : parse_guid(text);
		if (!bytes) {
			call.ret(0x80070057U);
			return;
		}
		call.write(call[1], *bytes);
		call.ret(0);
	});
	// The registry form of a GUID, "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}", from its sixteen bytes.
	const auto guid_text = [](const std::vector<uint8_t> &bytes) {
		static constexpr int order[16] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11};
		char text[40];
		int at = 0;
		text[at++] = '{';
		for (const int index : order) {
			if (index < 0) {
				text[at++] = '-';
				continue;
			}
			at += std::snprintf(text + at, 3, "%02X", bytes[size_t(index)]);
		}
		for (size_t index = 12; index < 16; ++index)
			at += std::snprintf(text + at, 3, "%02X", bytes[index]);
		text[at++] = '}';
		return widen_ascii(std::string_view(text, size_t(at)));
	};
	registry.add("StringFromGUID2", 3, [guid_text](ApiCall &call) {
		if (call.u32(2) < 39) {
			call.ret(0);
			return;
		}
		call.put_wide(call[1], guid_text(call.read(call[0], 16)), 39);
		call.ret(39);
	});
	// The same text in memory from the task allocator, which the caller frees with CoTaskMemFree.
	for (const char *name : {"StringFromCLSID", "StringFromIID"})
		registry.add(name, 2, [&context, guid_text](ApiCall &call) {
			const auto memory = context.allocator.allocate(39 * sizeof(char16_t), false);
			if (!memory) {
				call.store_pointer(call[1], 0);
				call.ret(0x8007000eU);
				return;
			}
			call.put_wide(memory, guid_text(call.read(call[0], 16)), 39);
			call.store_pointer(call[1], memory);
			call.ret(0);
		});
	registry.add("CoTaskMemAlloc", 1, [&context](ApiCall &call) { call.ret(context.allocator.allocate(call[0], false)); });
	registry.add("CoTaskMemFree", 1, [&context](ApiCall &call) {
		if (call[0]) context.allocator.release(call[0]);
	});
	registry.add("CoTaskMemRealloc", 2, [&context](ApiCall &call) {
		if (!call[0]) {
			call.ret(context.allocator.allocate(call[1], false));
			return;
		}
		const auto old = context.allocator.size(call[0]);
		const auto address = context.allocator.allocate(call[1], false);
		if (address && old != UINT64_MAX)
			call.write(address, call.read(call[0], std::min<uint64_t>(old, call[1])));
		if (address)
			context.allocator.release(call[0]);
		call.ret(address);
	});
	registry.add("RegisterDragDrop", 2, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("RevokeDragDrop", 1, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("DoDragDrop", 4, [](ApiCall &call) {
		if (call[3]) call.store<uint32_t>(call[3], 0);
		call.ret(0x40101);
	});
	registry.add("ReleaseStgMedium", 1, [](ApiCall &) {});
	// The data went to the clipboard as it was put there, so nothing is left to do for a thread in an apartment.
	registry.add("OleFlushClipboard", 0, [com, &context](ApiCall &call) {
		const auto found = com->threads.find(context.environment.teb());
		const bool joined = found != com->threads.end() && found->second.count;
		call.ret(joined || com->mta_threads ? s_ok : 0x80004005U);
	});
	// No data object is ever put on the clipboard, so none is the current one.
	registry.add("OleIsCurrentClipboard", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("OleGetClipboard", 1, [](ApiCall &call) {
		if (call[0]) call.store_pointer(call[0], 0);
		call.ret(e_notimpl);
	});
	// Raven's shell component puts a data object on the clipboard; without it there is no clipboard for one.
	registry.add("OleSetClipboard", 1, [](ApiCall &call) { call.ret(e_notimpl); });

	// BSTRs: a four-byte byte count precedes the characters, which are zero-terminated.
	const auto make_bstr = [&context](ApiCall &call, const uint8_t *bytes, size_t length) {
		const auto block = context.allocator.allocate(length + 4 + 2, false);
		if (!block) {
			call.ret(0);
			return;
		}
		std::vector<uint8_t> data(length + 6);
		std::memcpy(data.data(), &(const uint32_t &)(uint32_t(length)), 4);
		if (bytes)
			std::memcpy(data.data() + 4, bytes, length);
		call.write(block, data);
		call.ret(block + 4);
	};
	registry.add("SysAllocString", 1, [make_bstr](ApiCall &call) {
		if (!call[0]) {
			call.ret(0);
			return;
		}
		const auto text = call.wide(call[0], 1 << 24);
		make_bstr(call, reinterpret_cast<const uint8_t *>(text.data()), text.size() * 2);
	});
	registry.add("SysAllocStringLen", 2, [make_bstr](ApiCall &call) {
		const size_t count = call.u32(1);
		std::vector<uint8_t> bytes(count * 2);
		if (call[0] && count)
			bytes = call.read(call[0], count * 2);
		make_bstr(call, bytes.data(), bytes.size());
	});
	registry.add("SysAllocStringByteLen", 2, [make_bstr](ApiCall &call) {
		const size_t count = call.u32(1);
		std::vector<uint8_t> bytes(count);
		if (call[0] && count)
			bytes = call.read(call[0], count);
		make_bstr(call, bytes.data(), bytes.size());
	});
	registry.add("SysFreeString", 1, [&context](ApiCall &call) {
		if (call[0]) context.allocator.release(call[0] - 4);
	});
	// A VARIANT is 16 bytes in a 32-bit program and 24 in a 64-bit one: the type, three reserved words and the value, which may hold a pointer.
	registry.add("VariantInit", 1, [](ApiCall &call) {
		if (!call[0])
			return;
		call.write(call[0], std::vector<uint8_t>(call.pointer_width() == 4 ? 16 : 24));
	});
	registry.add("VariantClear", 1, [&context, &registry](ApiCall &call) {
		constexpr uint16_t vt_bstr = 8, vt_dispatch = 9, vt_unknown = 13, vt_byref = 0x4000, vt_array = 0x2000;
		if (!call[0]) {
			call.ret(0x80070057U);
			return;
		}
		const uint16_t type = call.load<uint16_t>(call[0]);
		const auto value = call.load_pointer(call[0] + 8);
		if (!(type & (vt_byref | vt_array)) && type == vt_bstr && value) {
			context.allocator.release(value - 4);
		} else if (!(type & (vt_byref | vt_array)) && (type == vt_dispatch || type == vt_unknown) && value) {
			// The object is told its reference is gone: Release is the third method of every interface.
			const auto table = call.load_pointer(value);
			const auto release = call.load_pointer(table + 2 * call.pointer_width());
			const uint64_t arguments[] = {value};
			context.call(release, arguments);
		}
		call.write(call[0], std::vector<uint8_t>(2));
		call.ret(0);
	});
	registry.add("SysStringLen", 1, [](ApiCall &call) { call.ret(call[0] ? call.load<uint32_t>(call[0] - 4) / 2 : 0); });
	registry.add("SysStringByteLen", 1, [](ApiCall &call) { call.ret(call[0] ? call.load<uint32_t>(call[0] - 4) : 0); });
	// SysReAllocString replaces the string a BSTR variable holds: the new copy is made before the old one is released.
	const auto reallocate = [&context, make_bstr](ApiCall &call, bool counted) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		const uint64_t old = call.load_pointer(call[0]);
		std::vector<uint8_t> bytes;
		if (call[1]) {
			const size_t count = counted ? call.u32(2) : call.wide(call[1], 1 << 24).size();
			bytes = count ? call.read(call[1], count * 2) : std::vector<uint8_t>{};
		}
		make_bstr(call, bytes.data(), bytes.size());
		if (!call.result)
			return;
		call.store_pointer(call[0], call.result);
		if (old)
			context.allocator.release(old - 4);
		call.ret(1);
	};
	registry.add("SysReAllocString", 2, [reallocate](ApiCall &call) { reallocate(call, false); });
	registry.add("SysReAllocStringLen", 3, [reallocate](ApiCall &call) { reallocate(call, true); });

	// Random bytes come from the host: RtlGenRandom (exported from advapi32 as SystemFunction036) and BCryptGenRandom.
	const auto random_bytes = [](ApiCall &call, uint64_t buffer, size_t length) {
		std::vector<uint8_t> bytes(length);
		for (size_t done = 0; done < length;) {
			const auto count = ::getrandom(bytes.data() + done, length - done, 0);
			if (count < 0 && errno != EINTR)
				return false;
			if (count > 0)
				done += size_t(count);
		}
		call.write(buffer, bytes);
		return true;
	};
	// The memory is mixed in place with a keystream that only this process (scope 0) or every process of the user in this prefix (scopes 1
	// and 2) can make again, so the same call hides it and shows it.
	const auto mix_memory = [](ApiCall &call, uint64_t length, uint32_t scope) {
		static const std::vector<uint8_t> process_key = [] {
			std::vector<uint8_t> key(32);
			for (size_t done = 0; done < key.size();) {
				const auto count = ::getrandom(key.data() + done, key.size() - done, 0);
				if (count > 0)
					done += size_t(count);
			}
			return key;
		}();
		const std::string shared_seed = "raven-protect-memory:" + prefix_tag() + ":" + std::to_string(::getuid());
		auto bytes = call.read(call[0], length);
		for (uint64_t block = 0; block * 32 < length; ++block) {
			auto digest = make_digest(0x800c);
			if (scope == 0)
				digest->update(process_key);
			else
				digest->update(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(shared_seed.data()), shared_seed.size()));
			digest->update(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
			const auto stream = digest->finish();
			for (size_t at = 0; at < 32 && block * 32 + at < length; ++at)
				bytes[block * 32 + at] ^= stream[at];
		}
		call.write(call[0], bytes);
	};
	// CryptProtectMemory and CryptUnprotectMemory take whole blocks of 16 bytes.
	const auto protect_memory = [mix_memory](ApiCall &call) {
		if (!call[0] || call.u32(1) % 16 || call.u32(2) > 2) {
			call.fail(87, 0);
			return;
		}
		mix_memory(call, call.u32(1), call.u32(2));
		call.ret(1);
	};
	// RtlEncryptMemory and RtlDecryptMemory, by the names that advapi32 exports them under, take blocks of 8 bytes and answer a status.
	const auto encrypt_memory = [mix_memory](ApiCall &call) {
		if (!call[0] || call.u32(1) % 8 || call.u32(2) > 2) {
			call.ret(0xc000000d);
			return;
		}
		mix_memory(call, call.u32(1), call.u32(2));
		call.ret(0);
	};
	registry.add("SystemFunction040", 3, encrypt_memory);
	registry.add("SystemFunction041", 3, encrypt_memory);
	registry.add("CryptProtectMemory", 3, protect_memory);
	registry.add("CryptUnprotectMemory", 3, protect_memory);
	registry.add("SystemFunction036", 2, [random_bytes](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		call.ret(random_bytes(call, call[0], call.u32(1)));
	});
	// The generator that Chromium asks for by name: it fills the buffer and always reports success.
	registry.add("ProcessPrng", 2, [random_bytes](ApiCall &call) {
		if (call[0] && call[1])
			call.ret(random_bytes(call, call[0], size_t(call[1])));
		else
			call.ret(1);
	});
	// Windows Runtime strings: a string handle points at a header (flags, length, two unused words, pointer to the characters). A string
	// of its own (new_hstring) is counted: a copy of it is the same string counted once more, and it is freed when its count ends. A
	// reference, flag 1, points at the caller's characters, and its copy is a string of its own.
	const auto make_hstring = [&context](ApiCall &call, uint64_t source, uint32_t length, uint64_t out) -> uint32_t {
		if (!out)
			return 0x80070057U;
		if (!length) {
			call.store_pointer(out, 0);
			return 0;
		}
		const auto text = call.read(source, size_t(length) * 2);
		const auto block = new_hstring(call, context, text);
		if (!block)
			return 0x8007000eU;
		call.store_pointer(out, block);
		return 0;
	};
	const auto count_of = [](ApiCall &call, uint64_t handle) { return handle + 16 + call.pointer_width(); };
	registry.add("WindowsCreateString", 3, [make_hstring](ApiCall &call) { call.ret(make_hstring(call, call[0], call.u32(1), call[2])); });
	registry.add("WindowsDuplicateString", 2, [make_hstring, count_of](ApiCall &call) {
		if (!call[1]) {
			call.ret(0x80070057U);
			return;
		}
		if (!call[0]) {
			call.store_pointer(call[1], 0);
			call.ret(0);
			return;
		}
		if (call.load<uint32_t>(call[0]) & 1) {
			call.ret(make_hstring(call, call.load_pointer(call[0] + 16), call.load<uint32_t>(call[0] + 4), call[1]));
			return;
		}
		call.store<int32_t>(count_of(call, call[0]), call.load<int32_t>(count_of(call, call[0])) + 1);
		call.store_pointer(call[1], call[0]);
		call.ret(0);
	});
	registry.add("WindowsCreateStringReference", 4, [](ApiCall &call) {
		if (!call[2] || !call[3]) {
			call.ret(0x80070057U);
			return;
		}
		if (!call.u32(1)) {
			call.store_pointer(call[3], 0);
			call.ret(0);
			return;
		}
		const size_t width = call.pointer_width();
		std::vector<uint8_t> header(16 + width);
		header[0] = 1;
		const uint32_t length = call.u32(1);
		std::memcpy(header.data() + 4, &length, 4);
		const uint64_t source = call[0];
		std::memcpy(header.data() + 16, &source, width);
		call.write(call[2], header);
		call.store_pointer(call[3], call[2]);
		call.ret(0);
	});
	registry.add("WindowsDeleteString", 1, [&context, count_of](ApiCall &call) {
		if (call[0] && !(call.load<uint32_t>(call[0]) & 1)) {
			const int32_t count = call.load<int32_t>(count_of(call, call[0])) - 1;
			if (count > 0)
				call.store<int32_t>(count_of(call, call[0]), count);
			else
				context.allocator.release(call[0]);
		}
		call.ret(0);
	});
	// A null string's buffer is an empty string, as on Windows: one per process, made the first time it is asked for.
	const auto empty_text = [&context, empty = std::make_shared<std::atomic<uint64_t>>(0)] {
		uint64_t text = empty->load(std::memory_order_acquire);
		if (!text) {
			const uint64_t made = context.allocator.allocate(2, true);
			if (made && !empty->compare_exchange_strong(text, made, std::memory_order_acq_rel))
				context.allocator.release(made);
			else
				text = made;
		}
		return text;
	};
	registry.add("WindowsGetStringRawBuffer", 2, [empty_text](ApiCall &call) {
		if (!call[0]) {
			if (call[1])
				call.store<uint32_t>(call[1], 0);
			call.ret(empty_text());
			return;
		}
		if (call[1])
			call.store<uint32_t>(call[1], call.load<uint32_t>(call[0] + 4));
		call.ret(call.load_pointer(call[0] + 16));
	});
	// A string built in place: the buffer is a string of its own whose characters the caller fills, then promotes to the string itself
	// once its terminator is still there. No characters need no buffer.
	registry.add("WindowsPreallocateStringBuffer", 3, [&context, empty_text](ApiCall &call) {
		if (!call[1] || !call[2]) {
			call.ret(0x80004003U);
			return;
		}
		if (!call.u32(0)) {
			call.store_pointer(call[1], empty_text());
			call.store_pointer(call[2], 0);
			call.ret(0);
			return;
		}
		const std::vector<uint8_t> room(size_t(call.u32(0)) * 2);
		const auto block = new_hstring(call, context, room);
		if (!block) {
			call.ret(0x8007000eU);
			return;
		}
		call.store_pointer(call[1], call.load_pointer(block + 16));
		call.store_pointer(call[2], block);
		call.ret(0);
	});
	registry.add("WindowsPromoteStringBuffer", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.ret(0x80004003U);
			return;
		}
		if (call[0] && call.load<uint16_t>(call.load_pointer(call[0] + 16) + uint64_t(call.load<uint32_t>(call[0] + 4)) * 2)) {
			call.ret(0x80070057U);
			return;
		}
		call.store_pointer(call[1], call[0]);
		call.ret(0);
	});
	registry.add("WindowsDeleteStringBuffer", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
		call.ret(0);
	});
	registry.add("WindowsGetStringLen", 1, [](ApiCall &call) { call.ret(call[0] ? call.load<uint32_t>(call[0] + 4) : 0); });
	registry.add("WindowsIsStringEmpty", 1, [](ApiCall &call) { call.ret(!call[0] || !call.load<uint32_t>(call[0] + 4)); });
	// Whether a null code unit lies before the string's end; a null string holds none.
	registry.add("WindowsStringHasEmbeddedNull", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.ret(0x80070057U);
			return;
		}
		bool found = false;
		if (call[0]) {
			const auto units = call.read(call.load_pointer(call[0] + 16), size_t(call.load<uint32_t>(call[0] + 4)) * 2);
			for (size_t at = 0; at + 1 < units.size() && !found; at += 2)
				found = !units[at] && !units[at + 1];
		}
		call.store<uint32_t>(call[1], found);
		call.ret(0);
	});
	// The characters of a string, a null string being the empty one.
	const auto text = [](ApiCall &call, uint64_t handle) {
		if (!handle)
			return std::u16string();
		const uint32_t length = call.load<uint32_t>(handle + 4);
		const auto bytes = call.read(call.load_pointer(handle + 16), size_t(length) * 2);
		std::u16string value(length, u'\0');
		std::memcpy(value.data(), bytes.data(), bytes.size());
		return value;
	};
	// A string of its own holding the characters, the null string for none.
	const auto make_text = [&context](ApiCall &call, const std::u16string &value, uint64_t out) -> uint32_t {
		if (value.empty()) {
			call.store_pointer(out, 0);
			return 0;
		}
		const auto block = new_hstring(call, context, std::vector<uint8_t>(reinterpret_cast<const uint8_t *>(value.data()),
			reinterpret_cast<const uint8_t *>(value.data() + value.size())));
		if (!block)
			return 0x8007000eU;
		call.store_pointer(out, block);
		return 0;
	};
	constexpr uint32_t invalid_argument = 0x80070057U, out_of_bounds = 0x8000000bU;
	registry.add("WindowsConcatString", 3, [text, make_text](ApiCall &call) {
		call.ret(call[2] ? make_text(call, text(call, call[0]) + text(call, call[1]), call[2]) : invalid_argument);
	});
	// The characters from a position to the end, or as many as asked for; a position or length past the end is out of bounds.
	const auto cut = [text, make_text](ApiCall &call, uint64_t handle, uint32_t start, std::optional<uint32_t> length, uint64_t out) {
		const auto value = text(call, handle);
		if (!out)
			return invalid_argument;
		if (start > value.size() || (length && uint64_t(start) + *length > value.size()))
			return out_of_bounds;
		return make_text(call, value.substr(start, length.value_or(std::u16string::npos)), out);
	};
	registry.add("WindowsSubstring", 3, [cut](ApiCall &call) { call.ret(cut(call, call[0], call.u32(1), std::nullopt, call[2])); });
	registry.add("WindowsSubstringWithSpecifiedLength", 4, [cut](ApiCall &call) {
		call.ret(cut(call, call[0], call.u32(1), call.u32(2), call[3]));
	});
	// The string without the characters of the set at its start or at its end.
	const auto trim = [text, make_text](ApiCall &call, bool start) {
		if (!call[1] || !call[2])
			return call.ret(invalid_argument);
		auto value = text(call, call[0]);
		const auto set = text(call, call[1]);
		if (start)
			value.erase(0, std::min(value.find_first_not_of(set), value.size()));
		else
			value.erase(value.find_last_not_of(set) + 1);
		call.ret(make_text(call, value, call[2]));
	};
	registry.add("WindowsTrimStringStart", 3, [trim](ApiCall &call) { trim(call, true); });
	registry.add("WindowsTrimStringEnd", 3, [trim](ApiCall &call) { trim(call, false); });
	// Every occurrence of one string, which may not be empty, replaced by another, from the start on.
	registry.add("WindowsReplaceString", 4, [text, make_text](ApiCall &call) {
		const auto from = text(call, call[1]), to = text(call, call[2]);
		if (from.empty() || !call[3])
			return call.ret(invalid_argument);
		auto value = text(call, call[0]);
		for (size_t at = value.find(from); at != value.npos; at = value.find(from, at + to.size()))
			value.replace(at, from.size(), to);
		call.ret(make_text(call, value, call[3]));
	});
	// Two strings in code unit order, a null string being the empty one.
	registry.add("WindowsCompareStringOrdinal", 3, [text](ApiCall &call) {
		if (!call[2]) {
			call.ret(0x80070057U);
			return;
		}
		const int order = text(call, call[0]).compare(text(call, call[1]));
		call.store<int32_t>(call[2], order < 0 ? -1 : order > 0 ? 1 : 0);
		call.ret(0);
	});
	// A language exception has nowhere to go.
	registry.add("RoOriginateLanguageException", 3, [](ApiCall &call) { call.ret(0); });
	// A type name split into the names it is made of, in the order they are written: "A`2<B, C`1<D>>" is A`2, B, C`1 and D. A generic name
	// takes as many arguments as its arity says, and the name must be whole, or the result is RO_E_METADATA_INVALID_TYPE_FORMAT.
	registry.add("RoParseTypeName", 3, [&context](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2]) {
			call.ret(0x80070057U);
			return;
		}
		const auto length = call.load<uint32_t>(call[0] + 4);
		const auto bytes = call.read(call.load_pointer(call[0] + 16), size_t(length) * 2);
		const std::u16string name(reinterpret_cast<const char16_t *>(bytes.data()), length);
		std::vector<std::u16string> parts;
		size_t at = 0;
		const auto skip = [&] {
			while (at < name.size() && name[at] == u' ')
				++at;
		};
		// One name and its arguments; false when the text is not a type name.
		std::function<bool()> parse = [&]() -> bool {
			skip();
			const size_t start = at;
			while (at < name.size() && name[at] != u'<' && name[at] != u'>' && name[at] != u',' && name[at] != u' ')
				++at;
			if (at == start)
				return false;
			const auto part = name.substr(start, at - start);
			parts.push_back(part);
			const auto tick = part.find(u'`');
			unsigned arity = 0;
			if (tick != std::u16string::npos) {
				for (size_t index = tick + 1; index < part.size(); ++index) {
					if (part[index] < u'0' || part[index] > u'9')
						return false;
					arity = arity * 10 + unsigned(part[index] - u'0');
				}
				if (!arity)
					return false;
			}
			skip();
			if (!arity)
				return at == name.size() || name[at] != u'<';
			if (at == name.size() || name[at] != u'<')
				return false;
			++at;
			for (unsigned index = 0; index < arity; ++index) {
				if (index) {
					skip();
					if (at == name.size() || name[at] != u',')
						return false;
					++at;
				}
				if (!parse())
					return false;
			}
			skip();
			if (at == name.size() || name[at] != u'>')
				return false;
			++at;
			skip();
			return true;
		};
		if (!parse() || at != name.size()) {
			call.ret(0x80000010U); // RO_E_METADATA_INVALID_TYPE_FORMAT
			return;
		}
		call.ret(hand_out_strings(call, context, parts, call[1], call[2]) ? 0 : 0x8007000eU);
	});
	// No API contract is installed: Raven describes Windows Runtime types one by one, not whole contracts.
	registry.add("RoIsApiContractPresent", 4, [](ApiCall &call) {
		if (call[3])
			call.store<uint8_t>(call[3], 0);
		call.ret(call[0] && call[3] ? 0 : 0x80070057U);
	});
	registry.add("RoIsApiContractMajorVersionPresent", 3, [](ApiCall &call) {
		if (call[2])
			call.store<uint8_t>(call[2], 0);
		call.ret(call[0] && call[2] ? 0 : 0x80070057U);
	});
	// Finding a type's metadata through the metadata dispenser is not served; the .NET runtime resolves namespaces instead.
	registry.add("RoGetMetaDataFile", 5, [](ApiCall &call) { call.ret(0x8000000FU); });
	// The metadata files that may describe a namespace: those of the Windows metadata folder (System32\WinMetadata unless the caller names
	// another) and of the package folders whose names are the namespace or one that encloses it, the most specific first, and the next
	// parts of the namespaces their names extend it by. The runtime's own Windows.winmd describes every Windows namespace it knows.
	registry.add("RoResolveNamespace", 8, [&context](ApiCall &call) {
		const size_t width = call.pointer_width();
		const auto text_of = [&](uint64_t handle) {
			if (!handle)
				return std::u16string();
			const auto length = call.load<uint32_t>(handle + 4);
			const auto bytes = call.read(call.load_pointer(handle + 16), size_t(length) * 2);
			return std::u16string(reinterpret_cast<const char16_t *>(bytes.data()), length);
		};
		const auto fold = [](std::u16string text) {
			for (auto &character : text)
				if (character >= u'A' && character <= u'Z')
					character = char16_t(character + 32);
			return text;
		};
		const auto name = text_of(call[0]);
		if (name.empty() || (!call[4] && !call[6])) {
			call.ret(0x80070057U);
			return;
		}
		std::vector<std::u16string> folders{call[1] ? text_of(call[1]) : u"C:\\Windows\\System32\\WinMetadata"};
		for (uint32_t index = 0; index < call.u32(2) && call[3]; ++index)
			folders.push_back(text_of(call.load_pointer(call[3] + index * width)));
		std::vector<std::pair<size_t, std::u16string>> files;
		std::vector<std::u16string> below;
		const auto key = fold(name);
		for (const auto &folder : folders) {
			const auto resolved = context.paths.resolve(folder);
			std::error_code error;
			if (!resolved || !resolved->exists || !std::filesystem::is_directory(resolved->host, error))
				continue;
			for (const auto &entry : std::filesystem::directory_iterator(resolved->host, error)) {
				const auto file = from_utf8(entry.path().filename().string());
				if (file.size() <= 6 || fold(file.substr(file.size() - 6)) != u".winmd")
					continue;
				const auto stem = fold(file.substr(0, file.size() - 6));
				if (key == stem || (key.size() > stem.size() && key.starts_with(stem) && key[stem.size()] == u'.'))
					files.emplace_back(stem.size(), folder + u"\\" + file);
				else if (stem.size() > key.size() && stem.starts_with(key) && stem[key.size()] == u'.') {
					const auto rest = file.substr(key.size() + 1, file.size() - 6 - key.size() - 1);
					const auto part = rest.substr(0, rest.find(u'.'));
					if (std::none_of(below.begin(), below.end(), [&](const auto &known) { return fold(known) == fold(part); }))
						below.push_back(part);
				}
			}
		}
		if (files.empty() && below.empty()) {
			// The traced failure says which namespace was asked for.
			if (std::getenv("RAVEN_TRACE_FAIL"))
				std::fprintf(stderr, "raven: no Windows Runtime metadata for %s\n", to_utf8(name).c_str());
			call.ret(0x8000000FU); // RO_E_METADATA_NAME_NOT_FOUND
			return;
		}
		std::stable_sort(files.begin(), files.end(), [](const auto &left, const auto &right) { return left.first > right.first; });
		const auto hand_out = [&](const std::vector<std::u16string> &texts, uint64_t count, uint64_t out) {
			return hand_out_strings(call, context, texts, count, out);
		};
		std::vector<std::u16string> paths;
		for (const auto &[_, path] : files)
			paths.push_back(path);
		if (call[4] && call[5] ? !hand_out(paths, call[4], call[5]) : false) {
			call.ret(0x8007000eU);
			return;
		}
		if (call[6] && call[7] ? !hand_out(below, call[6], call[7]) : false) {
			call.ret(0x8007000eU);
			return;
		}
		call.ret(0);
	});
	registry.add("RoGetParameterizedTypeInstanceIID", 5, [](ApiCall &call) { call.ret(0x80004001U); });
	// No Windows Runtime class exists here: initialization joins the thread to a COM apartment like CoInitializeEx without OLE 1.0 DDE
	// (RO_INIT_MULTITHREADED is 1), and every activation reports that the class is not registered.
	registry.add("RoInitialize", 1, [initialize](ApiCall &call) { initialize(call, call.u32(0) == 1 ? 4 : 6); });
	registry.add("RoUninitialize", 0, uninitialize);
	registry.add("RoGetActivationFactory", 3, [](ApiCall &call) {
		// The traced failure says which class was asked for.
		static const bool traced = std::getenv("RAVEN_TRACE_FAIL") != nullptr;
		if (traced && call[0]) {
			std::string name;
			try {
				const auto length = std::min<uint32_t>(call.load<uint32_t>(call[0] + 4), 200);
				const auto text = call.read(call.load_pointer(call[0] + 16), length * 2);
				for (size_t i = 0; i < length; ++i) name.push_back(text[i * 2 + 1] ? '?' : char(text[i * 2]));
			} catch (const ApiFault &) {}
			std::fprintf(stderr, "raven: no Windows Runtime class %s\n", name.c_str());
		}
		if (call[2])
			call.store_pointer(call[2], 0);
		call.ret(0x80040154U);
	});
	registry.add("RoActivateInstance", 2, [](ApiCall &call) {
		if (call[1])
			call.store_pointer(call[1], 0);
		call.ret(0x80040154U);
	});
	// Event tracing: there is no session to receive events, so registrations succeed and events go nowhere.
	registry.add("RegisterTraceGuidsW", 8, [](ApiCall &call) {
		if (call[7])
			call.store_pointer(call[7], 1);
		call.ret(0);
	});
	registry.add("UnregisterTraceGuids", 1, [](ApiCall &call) { call.ret(0); });
	// No session listens to any provider.
	registry.add("EventProviderEnabled", 3, [](ApiCall &call) { call.ret(0); });
	// Each thread carries an activity ID, all zeros until set; a created one is a fresh random GUID.
	auto activities = std::make_shared<std::map<uint64_t, std::array<uint8_t, 16>>>();
	registry.add("EventActivityIdControl", 2, [activities, &context](ApiCall &call) {
		const auto code = call.u32(0);
		if (code < 1 || code > 5 || !call[1]) {
			call.ret(87);
			return;
		}
		auto &current = (*activities)[context.environment.teb()];
		std::array<uint8_t, 16> given{}, fresh{};
		if (code == 2 || code == 4) {
			const auto bytes = call.read(call[1], 16);
			std::copy(bytes.begin(), bytes.end(), given.begin());
		}
		if (code == 3 || code == 5) {
			if (::getrandom(fresh.data(), fresh.size(), 0) != ssize_t(fresh.size())) {
				call.ret(31);
				return;
			}
			fresh[6] = uint8_t((fresh[6] & 0x0f) | 0x40);
			fresh[8] = uint8_t((fresh[8] & 0x3f) | 0x80);
		}
		const auto previous = current;
		if (code == 2 || code == 4) current = given;
		if (code == 5) current = fresh;
		if (code == 1 || code == 4 || code == 5) call.write(call[1], std::vector<uint8_t>(previous.begin(), previous.end()));
		if (code == 3) call.write(call[1], std::vector<uint8_t>(fresh.begin(), fresh.end()));
		call.ret(0);
	});
	registry.add("EventRegister", 4, [](ApiCall &call) {
		if (call[3])
			call.store<uint64_t>(call[3], 1);
		call.ret(0);
	});
	registry.add("EventUnregister", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("EventSetInformation", 4, [](ApiCall &call) { call.ret(0); });
	registry.add("EventWriteTransfer", 6, [](ApiCall &call) { call.ret(0); });
	registry.add("EventEnabled", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("TraceEvent", 2, [](ApiCall &call) { call.ret(0); });
	// No tracing sessions are created here. Controllers receive a system status, never a successful stop of a nonexistent session.
	const auto trace_control = [](ApiCall &call, bool wide, bool control) {
		try {
			if (!call[2] || (!call[0] && !call[1]) || (control && call.u32(3) > 5)) {
				call.ret(87);
				return;
			}
			if (call.load<uint32_t>(call[2]) < 48) {
				call.ret(24);
				return;
			}
			if (!call[1] || (wide ? call.wide(call[1], 1025).empty() : call.narrow(call[1], 1025).empty())) {
				call.ret(87);
				return;
			}
			call.ret(4201);
		} catch (const ApiFault &) {
			call.ret(998);
		}
	};
	registry.add("StopTraceA", 3, [trace_control](ApiCall &call) { trace_control(call, false, false); });
	registry.add("StopTraceW", 3, [trace_control](ApiCall &call) { trace_control(call, true, false); });
	registry.add("ControlTraceA", 4, [trace_control](ApiCall &call) { trace_control(call, false, true); });
	registry.add("ControlTraceW", 4, [trace_control](ApiCall &call) { trace_control(call, true, true); });
	const auto start_trace = [](ApiCall &call, bool wide) {
		try {
			if (!call[0] || !call[1] || !call[2] || (wide ? call.wide(call[1], 1025).empty() : call.narrow(call[1], 1025).empty()))
				call.ret(87);
			else if (call.load<uint32_t>(call[2]) < 48)
				call.ret(24);
			else
				call.ret(50);
		} catch (const ApiFault &) {
			call.ret(998);
		}
	};
	registry.add("StartTraceA", 3, [start_trace](ApiCall &call) { start_trace(call, false); });
	registry.add("StartTraceW", 3, [start_trace](ApiCall &call) { start_trace(call, true); });
	// Proxy discovery: no proxy is configured, so sessions open and every lookup answers "connect directly".
	// The event log: a source opens, and what a program reports there goes nowhere, as no one reads it; RAVEN_TRACE_DEBUG prints it, which
	// is often the reason a program gave up.
	struct EventSource : KernelObject {};
	for (const bool wide : {true, false}) {
		// Windows opens a log by any name, the application log for one it does not have; the logs here are empty.
		for (const char *name : {wide ? "OpenEventLogW" : "OpenEventLogA", wide ? "RegisterEventSourceW" : "RegisterEventSourceA"})
		registry.add(name, 2, [&context](ApiCall &call) {
			const auto made = context.objects.add_object(std::make_shared<EventSource>());
			if (made.status) {
				call.fail(8, 0);
				return;
			}
			call.ret(made.value);
		});
		registry.add(wide ? "ReportEventW" : "ReportEventA", 9, [&context, wide](ApiCall &call) {
			if (!context.objects.object_as<EventSource>(call[0])) {
				call.fail(6);
				return;
			}
			static const bool shown = std::getenv("RAVEN_TRACE_DEBUG") != nullptr;
			if (shown)
				for (uint32_t index = 0; index < (call.u32(5) & 0xffff) && call[7]; ++index)
					if (const uint64_t text = call.load_pointer(call[7] + index * call.pointer_width()))
						std::fprintf(stderr, "event: %s\n", wide ? to_utf8(call.wide(text, size_t(1) << 20)).c_str() : call.narrow(text, size_t(1) << 20).c_str());
			call.ret(1);
		});
	}
	for (const char *name : {"DeregisterEventSource", "CloseEventLog"})
		registry.add(name, 1, [&context](ApiCall &call) {
			if (!context.objects.object_as<EventSource>(call[0])) {
				call.fail(6);
				return;
			}
			context.objects.close(call[0]);
			call.ret(1);
		});
	const auto on_log = [&registry, &context](std::string name, size_t words, std::function<void(ApiCall &)> body) {
		registry.add(std::move(name), words, [&context, body = std::move(body)](ApiCall &call) {
			if (context.objects.object_as<EventSource>(call[0]))
				body(call);
			else
				call.fail(6);
		});
	};
	for (const char *name : {"GetNumberOfEventLogRecords", "GetOldestEventLogRecord"})
		on_log(name, 2, [](ApiCall &call) {
			if (!call[1]) {
				call.fail(87);
				return;
			}
			call.store<uint32_t>(call[1], 0);
			call.ret(1);
		});
	on_log("NotifyChangeEventLog", 2, [](ApiCall &call) { call.ret(1); });
	// GetEventLogInformation(log, 0, EVENTLOG_FULL_INFORMATION, size, needed)
	on_log("GetEventLogInformation", 5, [](ApiCall &call) {
		if (call.u32(1) || !call[2] || !call[4]) {
			call.fail(87);
			return;
		}
		call.store<uint32_t>(call[4], 4);
		if (call.u32(3) < 4) {
			call.fail(122);
			return;
		}
		call.store<uint32_t>(call[2], 0);
		call.ret(1);
	});
	for (const std::string letter : {"W", "A"}) {
		// ReadEventLog(log, flags, record, buffer, size, read, needed): the end of the log comes at once.
		on_log("ReadEventLog" + letter, 7, [](ApiCall &call) {
			if (!call[3] || !call[5] || !call[6]) {
				call.fail(87);
				return;
			}
			call.store<uint32_t>(call[5], 0);
			call.store<uint32_t>(call[6], 0);
			call.fail(38);
		});
		on_log("ClearEventLog" + letter, 2, [](ApiCall &call) { call.ret(1); });
		on_log("BackupEventLog" + letter, 2, [](ApiCall &call) { call.fail(5); });
		registry.add("OpenBackupEventLog" + letter, 2, [](ApiCall &call) { call.fail(call[1] ? 2 : 87); });
	}
	// No error object is set for the thread.
	registry.add("GetErrorInfo", 2, [](ApiCall &call) {
		if (call[1])
			call.store_pointer(call[1], 0);
		call.ret(1);
	});
	registry.add("SetErrorInfo", 2, [](ApiCall &call) { call.ret(0); });
	// One NUMA node holds every processor.
	registry.add("GetNumaHighestNodeNumber", 1, [](ApiCall &call) {
		if (call[0])
			call.store<uint32_t>(call[0], 0);
		call.ret(1);
	});
	// Node 0 for every processor the machine has in group 0; any other processor has no node.
	const auto processors = [] { return uint32_t(std::max(1L, std::min(64L, ::sysconf(_SC_NPROCESSORS_ONLN)))); };
	registry.add("GetNumaProcessorNode", 2, [processors](ApiCall &call) {
		const bool known = (call[0] & 0xff) < processors();
		call.store<uint8_t>(call[1], known ? 0 : 0xff);
		if (known)
			call.ret(1);
		else
			call.fail(87);
	});
	registry.add("GetNumaProcessorNodeEx", 2, [processors](ApiCall &call) {
		const bool known = call[0] && call.load<uint16_t>(call[0]) == 0 && call.load<uint8_t>(call[0] + 2) < processors();
		call.store<uint16_t>(call[1], known ? 0 : 0xffff);
		if (known)
			call.ret(1);
		else
			call.fail(87);
	});
	// Private namespaces: a boundary describes who shares one, and the objects a program names inside it behave as named objects do.
	struct PrivateNamespace : KernelObject {};
	registry.add("CreateBoundaryDescriptorW", 2, [&context](ApiCall &call) { call.ret(context.allocator.allocate(64, true)); });
	registry.add("AddSIDToBoundaryDescriptor", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("AddIntegrityLabelToBoundaryDescriptor", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("DeleteBoundaryDescriptor", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
	});
	for (const auto *name : {"CreatePrivateNamespaceW", "OpenPrivateNamespaceW"})
		registry.add(name, std::string_view(name).starts_with("Create") ? 3 : 2, [&context](ApiCall &call) {
			const auto made = context.objects.add_object(std::make_shared<PrivateNamespace>());
			if (made.status) {
				call.fail(8, 0);
				return;
			}
			call.ret(made.value);
		});
	registry.add("ClosePrivateNamespace", 2, [&context](ApiCall &call) {
		if (!context.objects.object_as<PrivateNamespace>(call[0])) {
			call.fail(6);
			return;
		}
		context.objects.close(call[0]);
		call.ret(1);
	});
#ifndef RAVEN_OPENSSL
	// Without the HTTP client, sessions open and close and nothing more.
	struct WinHttpSession : KernelObject {};
	registry.add("WinHttpOpen", 5, [&context](ApiCall &call) {
		const auto made = context.objects.add_object(std::make_shared<WinHttpSession>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("WinHttpCloseHandle", 1, [&context](ApiCall &call) {
		if (!context.objects.object_as<WinHttpSession>(call[0])) {
			call.fail(6);
			return;
		}
		context.objects.close(call[0]);
		call.ret(1);
	});
	registry.add("WinHttpSetTimeouts", 5, [](ApiCall &call) { call.ret(1); });
#endif
	registry.add("WinHttpGetIEProxyConfigForCurrentUser", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		// WINHTTP_CURRENT_USER_IE_PROXY_CONFIG: auto-detect flag and three string pointers, all empty.
		call.write(call[0], std::vector<uint8_t>(call.pointer_width() == 4 ? 16 : 32));
		call.ret(1);
	});
	// The default WinHTTP proxy is none, as on a machine where netsh never set one; setting one is accepted and not used.
	registry.add("WinHttpGetDefaultProxyConfiguration", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		std::vector<uint8_t> info(call.pointer_width() == 4 ? 12 : 24);
		info[0] = 1;
		call.write(call[0], info);
		call.ret(1);
	});
	registry.add("WinHttpSetDefaultProxyConfiguration", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		call.ret(1);
	});
	registry.add("WinHttpDetectAutoProxyConfigUrl", 2, [](ApiCall &call) { call.fail(12180); });
	registry.add("WinHttpGetProxyForUrl", 4, [](ApiCall &call) {
		if (!call[3]) {
			call.fail(87);
			return;
		}
		// WINHTTP_PROXY_INFO: the access type (1 is no proxy) and two empty string pointers.
		std::vector<uint8_t> info(call.pointer_width() == 4 ? 12 : 24);
		info[0] = 1;
		call.write(call[3], info);
		call.ret(1);
	});
	// Windows of another scale are never hosted, so the hosting behavior is only remembered: 0 is DPI_HOSTING_BEHAVIOR_DEFAULT.
	auto hosting = std::make_shared<int32_t>(0);
	registry.add("SetThreadDpiHostingBehavior", 1, [hosting](ApiCall &call) {
		const auto value = int32_t(call.u32(0));
		if (value < 0 || value > 1) {
			call.ret(uint64_t(-1));
			return;
		}
		call.ret(uint64_t(int64_t(std::exchange(*hosting, value))));
	});
	registry.add("GetThreadDpiHostingBehavior", 0, [hosting](ApiCall &call) { call.ret(uint64_t(int64_t(*hosting))); });
	// advapi32 security helpers that need no token or policy database.
	registry.add("AllocateAndInitializeSid", 11, [&context](ApiCall &call) {
		const uint8_t count = uint8_t(call[1]);
		if (count < 1 || count > 8) {
			call.fail(87);
			return;
		}
		std::vector<uint8_t> sid(8 + count * 4);
		sid[0] = 1;
		sid[1] = count;
		const auto authority = call.read(call[0], 6);
		std::memcpy(sid.data() + 2, authority.data(), 6);
		for (uint8_t index = 0; index < count; ++index) {
			const uint32_t part = call.u32(2 + index);
			std::memcpy(sid.data() + 8 + index * 4, &part, 4);
		}
		const auto block = context.allocator.allocate(sid.size(), false);
		if (!block) {
			call.fail(8);
			return;
		}
		call.write(block, sid);
		call.store_pointer(call[10], block);
		call.ret(1);
	});
	registry.add("FreeSid", 1, [&context](ApiCall &call) {
		if (call[0]) context.allocator.release(call[0]);
		call.ret(0);
	});
	registry.add("CheckTokenMembership", 3, [](ApiCall &call) {
		// The groups are those of the interactive desktop logon the token reports: the account, Users, Everyone, INTERACTIVE, CONSOLE
		// LOGON, Authenticated Users, This Organization, LOCAL and the logon session. Administrators (S-1-5-32-544) counts only in an
		// elevated process, since without elevation it is held for denying access alone.
		const auto count = call.read(call[1] + 1, 1)[0];
		if (count > 15) {
			call.fail(87, 0);
			return;
		}
		const auto wanted = call.read(call[1], 8 + 4 * size_t(count));
		std::vector<std::vector<uint8_t>> held{user_sid(), make_sid(5, {32, 545}), make_sid(1, {0}), make_sid(5, {4}), make_sid(2, {1}),
			make_sid(5, {11}), make_sid(5, {15}), make_sid(2, {0}), make_sid(5, {5, 0, 1})};
		if (process_elevated())
			held.push_back(make_sid(5, {32, 544}));
		call.store<uint32_t>(call[2], std::find(held.begin(), held.end(), wanted) != held.end());
		call.ret(1);
	});
	registry.add("IsTextUnicode", 3, [](ApiCall &call) {
		const size_t size = call.u32(1);
		const auto bytes = call.read(call[0], size);
		uint32_t tests = call[2] ? call.load<uint32_t>(call[2]) : 0xffffffffU;
		uint32_t found = 0;
		const bool even = size % 2 == 0;
		if (even && size >= 2 && (tests & 0x20) && bytes[0] == 0xff && bytes[1] == 0xfe) found |= 0x20;
		if (even && size >= 2 && (tests & 0x40) && bytes[0] == 0xfe && bytes[1] == 0xff) found |= 0x40;
		// Plain text with zero bytes in every second position is UTF-16 in this host's byte order.
		if (even && size >= 4 && (tests & 0x8000)) {
			size_t zeros = 0;
			for (size_t at = 1; at < size; at += 2)
				if (bytes[at] == 0 && bytes[at - 1] != 0)
					++zeros;
			if (zeros * 3 > size / 2 * 2)
				found |= 0x8000;
		}
		if (call[2]) call.store<uint32_t>(call[2], found);
		call.ret(found != 0);
	});

	// CryptoAPI hashing over the digests Raven implements.
	auto crypt = std::make_shared<CryptState>(hive);
	// CryptAcquireContext(provider, container, name, type, flags). A named container is there from when a program makes it until one deletes
	// it; the default one, which has no name, always is.
	registry.add("CryptAcquireContextW", 5, [crypt](ApiCall &call) {
		constexpr uint32_t new_key_set = 8, delete_key_set = 0x10, machine_key_set = 0x20, verify_context = 0xf0000000;
		constexpr uint32_t bad_key_set = 0x80090016, key_set_exists = 0x8009000f, no_memory = 8;
		const uint32_t flags = call.u32(4);
		const bool temporary = (flags & verify_context) == verify_context;
		const KeyContainer container{(flags & machine_key_set) != 0, call[1] && !temporary ? call.wide(call[1], 512) : std::u16string()};
		const bool known = container.name.empty() || crypt->containers.exists(container);
		if (flags & new_key_set ? known && !container.name.empty() : !known) {
			call.fail(known ? key_set_exists : bad_key_set);
			return;
		}
		if (flags & delete_key_set) {
			crypt->containers.erase(container);
			call.ret(1);
			return;
		}
		if (!known && !crypt->containers.create(container)) {
			call.fail(no_memory);
			return;
		}
		const auto handle = crypt->next++;
		crypt->providers[handle] = 1;
		if (!temporary) {
			crypt->container_of[handle] = container;
			for (const auto &[use, blob] : crypt->containers.pairs(container))
				if (const auto key = rsa_key(blob))
					crypt->user_keys[{handle, use}] = *key;
		}
		call.store_pointer(call[0], handle);
		call.ret(1);
	});
	// CryptGenRandom(provider, length, buffer): random bytes from the host's generator.
	registry.add("CryptGenRandom", 3, [crypt](ApiCall &call) {
		const uint32_t length = call.u32(1);
		if (!crypt->providers.contains(call[0]) || (length && !call[2]) || length > (64u << 20)) {
			call.fail(87);
			return;
		}
		std::vector<uint8_t> bytes(length);
		for (size_t done = 0; done < bytes.size();) {
			const auto got = ::getrandom(bytes.data() + done, bytes.size() - done, 0);
			if (got <= 0) {
				call.fail(0x80090020U);
				return;
			}
			done += size_t(got);
		}
		call.write(call[2], bytes);
		call.ret(1);
	});
	registry.add("CryptContextAddRef", 3, [crypt](ApiCall &call) {
		const auto found = crypt->providers.find(call[0]);
		if (call[1] || call.u32(2) || found == crypt->providers.end()) {
			call.fail(87);
			return;
		}
		++found->second;
		call.ret(1);
	});
	// The provider goes when its last reference is released.
	registry.add("CryptReleaseContext", 2, [crypt](ApiCall &call) {
		if (const auto found = crypt->providers.find(call[0]); found != crypt->providers.end() && --found->second) {
			call.ret(1);
			return;
		}
		crypt->providers.erase(call[0]);
		crypt->container_of.erase(call[0]);
		crypt->enumeration.erase(call[0]);
		crypt->container_enumeration.erase(call[0]);
		std::erase_if(crypt->user_keys, [&](const auto &entry) { return entry.first.first == call[0]; });
		call.ret(1);
	});
	// advapi32's MD5 keeps its state in the caller's MD5_CTX: the bit count (two words), the four state words, the pending bytes and
	// the digest, at offsets 0, 8, 24 and 88.
	registry.add("MD5Init", 1, [](ApiCall &call) {
		std::vector<uint8_t> context(104);
		const uint32_t initial[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
		std::memcpy(context.data() + 8, initial, 16);
		call.write(call[0], context);
	});
	const auto md5_feed = [](std::vector<uint8_t> &context, std::span<const uint8_t> data) {
		uint64_t bits;
		std::memcpy(&bits, context.data(), 8);
		size_t filled = size_t(bits >> 3) & 63;
		bits += uint64_t(data.size()) * 8;
		std::memcpy(context.data(), &bits, 8);
		std::array<uint32_t, 4> state;
		std::memcpy(state.data(), context.data() + 8, 16);
		for (const auto byte : data) {
			context[24 + filled++] = byte;
			if (filled == 64) {
				md5_block(state, context.data() + 24);
				filled = 0;
			}
		}
		std::memcpy(context.data() + 8, state.data(), 16);
	};
	registry.add("MD5Update", 3, [md5_feed](ApiCall &call) {
		auto context = call.read(call[0], 104);
		md5_feed(context, call.read(call[1], call.u32(2)));
		call.write(call[0], context);
	});
	registry.add("MD5Final", 1, [md5_feed](ApiCall &call) {
		auto context = call.read(call[0], 104);
		uint64_t bits;
		std::memcpy(&bits, context.data(), 8);
		const size_t filled = size_t(bits >> 3) & 63;
		// 0x80, zeros up to 56 bytes into a block, then the bit count before the padding.
		std::vector<uint8_t> padding(filled < 56 ? 56 - filled : 120 - filled);
		padding[0] = 0x80;
		md5_feed(context, padding);
		std::vector<uint8_t> length(8);
		std::memcpy(length.data(), &bits, 8);
		md5_feed(context, length);
		std::memcpy(context.data() + 88, context.data() + 8, 16);
		call.write(call[0], context);
	});
	registry.add("CryptCreateHash", 5, [crypt](ApiCall &call) {
		auto digest = make_digest(call.u32(1));
		if (!crypt->providers.contains(call[0]) || !digest) {
			call.fail(digest ? 0x80090016U : 0x80090008U);
			return;
		}
		const auto handle = crypt->next++;
		crypt->hashes[handle] = std::move(digest);
		crypt->hash_provider[handle] = call[0];
		crypt->hash_algorithm[handle] = call.u32(1);
		call.store_pointer(call[4], handle);
		call.ret(1);
	});
	// A copy of a hash as it stands: its data so far, a value set on it and its provider.
	registry.add("CryptDuplicateHash", 4, [crypt](ApiCall &call) {
		const auto found = crypt->hashes.find(call[0]);
		if (call[1] || call.u32(2) || !call[3] || found == crypt->hashes.end()) {
			call.fail(found == crypt->hashes.end() ? 6 : 87);
			return;
		}
		const auto handle = crypt->next++;
		crypt->hashes[handle] = found->second->clone();
		if (const auto fixed = crypt->hash_values.find(call[0]); fixed != crypt->hash_values.end())
			crypt->hash_values[handle] = fixed->second;
		crypt->hash_provider[handle] = crypt->hash_provider[call[0]];
		crypt->hash_algorithm[handle] = crypt->hash_algorithm[call[0]];
		call.store_pointer(call[3], handle);
		call.ret(1);
	});
	registry.add("CryptHashData", 4, [crypt](ApiCall &call) {
		const auto found = crypt->hashes.find(call[0]);
		if (found == crypt->hashes.end()) {
			call.fail(6);
			return;
		}
		found->second->update(call.read(call[1], call.u32(2)));
		call.ret(1);
	});
	registry.add("CryptGetHashParam", 5, [crypt](ApiCall &call) {
		const auto found = crypt->hashes.find(call[0]);
		if (found == crypt->hashes.end()) {
			call.fail(6);
			return;
		}
		const uint32_t what = call.u32(1);
		if (what == 4) {
			call.store<uint32_t>(call[2], uint32_t(found->second->size()));
			call.store<uint32_t>(call[3], 4);
			call.ret(1);
			return;
		}
		if (what != 2) {
			call.fail(0x80090008U);
			return;
		}
		const auto fixed = crypt->hash_values.find(call[0]);
		auto value = fixed != crypt->hash_values.end() ? fixed->second : found->second->clone()->finish();
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		call.store<uint32_t>(call[3], uint32_t(value.size()));
		if (!call[2]) {
			call.ret(1);
			return;
		}
		if (capacity < value.size()) {
			call.fail(234);
			return;
		}
		call.write(call[2], value);
		call.ret(1);
	});
	// Imports a key blob for a provider and hands its handle out through the last pointer; the exchange key decrypts a SIMPLEBLOB.
	const auto import_key = [crypt](ApiCall &call, uint64_t provider, const std::vector<uint8_t> &blob, uint64_t exchange, uint64_t out, bool oaep = false) {
		if (!crypt->providers.contains(provider)) {
			call.fail(6);
			return;
		}
		// PLAINTEXTKEYBLOB of a session key: BLOBHEADER (type 8, version, algorithm), the secret's length and the secret.
		if (blob.size() >= 12 && blob[0] == 8) {
			uint32_t algorithm = 0, length = 0;
			std::memcpy(&algorithm, blob.data() + 4, 4);
			std::memcpy(&length, blob.data() + 8, 4);
			const auto *known = session_algorithm(algorithm);
			if (!known || blob.size() < 12 + size_t(length) || !length || (known->fixed && length != known->fixed) || exchange) {
				call.fail(known ? 0x80090005U : 0x80090008U);
				return;
			}
			CryptState::Key key{};
			key.algorithm = algorithm;
			key.secret.assign(blob.begin() + 12, blob.begin() + 12 + length);
			const auto handle = crypt->next++;
			crypt->keys[handle] = std::move(key);
			call.store_pointer(out, handle);
			call.ret(1);
			return;
		}
		// SIMPLEBLOB: a session key sealed for the exchange key, the one given or else the provider's own.
		if (blob.size() > 12 && blob[0] == 1) {
			const auto given = crypt->keys.find(exchange);
			const auto own = crypt->user_keys.find({provider, 1});
			const auto *opener = given != crypt->keys.end() ? &given->second : !exchange && own != crypt->user_keys.end() ? &own->second : nullptr;
			CryptState::Key key{};
			std::memcpy(&key.algorithm, blob.data() + 4, 4);
			const auto secret = opener ? rsa_open(*opener, std::span(blob).subspan(12), oaep) : std::nullopt;
			const auto *known = session_algorithm(key.algorithm);
			if (!known || !secret || secret->empty() || (known->fixed && secret->size() != known->fixed)) {
				call.fail(!known ? 0x80090008U : !opener ? 0x8009000dU : 0x80090005U);
				return;
			}
			key.secret = *secret;
			const auto handle = crypt->next++;
			crypt->keys[handle] = std::move(key);
			call.store_pointer(out, handle);
			call.ret(1);
			return;
		}
		auto key = rsa_key(blob);
		if (!key) {
			call.fail(0x8009000aU);
			return;
		}
		const auto handle = crypt->next++;
		if (!key->private_blob.empty())
			crypt->keep_pair(provider, key->pair_algorithm == 0x2400 ? 2U : 1U, *key);
		crypt->keys[handle] = std::move(*key);
		call.store_pointer(out, handle);
		call.ret(1);
	};
	registry.add("CryptImportKey", 6, [import_key](ApiCall &call) {
		import_key(call, call[0], call.read(call[1], call.u32(2)), call[3], call[5], call.u32(4) & 0x40);
	});
	// CryptImportPublicKeyInfo(Ex) takes the public key of a certificate (CERT_PUBLIC_KEY_INFO: the algorithm's object identifier and
	// parameters, then the key's bit string), which for RSA holds a DER RSAPublicKey, and imports it as the PUBLICKEYBLOB it amounts to.
	const auto import_public = [import_key](ApiCall &call, uint64_t info, uint32_t algorithm, uint64_t out) {
		const size_t width = call.pointer_width();
		if (!info || !out) {
			call.fail(87);
			return;
		}
		const auto oid = call.narrow(call.load_pointer(info), 64);
		const auto key = call.read(call.load_pointer(info + 4 * width), call.load<uint32_t>(info + 3 * width));
		const auto numbers = rsa_public_key(key);
		if (oid != "1.2.840.113549.1.1.1" || !numbers || numbers->second.size() > 4 || numbers->first.size() % 2) {
			call.fail(0x80092002U);
			return;
		}
		const auto &[modulus, exponent] = *numbers;
		std::vector<uint8_t> blob{6, 2, 0, 0};
		const uint32_t words[]{algorithm ? algorithm : 0xa400U, 0x31415352U, uint32_t(modulus.size() * 8), [&] {
			uint32_t value = 0;
			for (const auto byte : exponent)
				value = value << 8 | byte;
			return value;
		}()};
		for (const auto word : words)
			for (int shift = 0; shift < 32; shift += 8)
				blob.push_back(uint8_t(word >> shift));
		blob.insert(blob.end(), modulus.rbegin(), modulus.rend());
		import_key(call, call[0], blob, 0, out);
	};
	registry.add("CryptImportPublicKeyInfo", 4, [import_public](ApiCall &call) { import_public(call, call[2], 0, call[3]); });
	registry.add("CryptImportPublicKeyInfoEx", 7, [import_public](ApiCall &call) { import_public(call, call[2], call.u32(3), call[6]); });
	// A public key goes out as the PUBLICKEYBLOB it came in as, a session key as a PLAINTEXTKEYBLOB or sealed for an exchange key as a
	// SIMPLEBLOB; a null buffer asks for the length.
	registry.add("CryptExportKey", 6, [crypt](ApiCall &call) {
		const auto key = crypt->keys.find(call[0]);
		if (key == crypt->keys.end()) {
			call.fail(6);
			return;
		}
		std::vector<uint8_t> blob = key->second.blob;
		if (key->second.algorithm && call.u32(2) == 8 && !call[1]) {
			const auto &secret = key->second.secret;
			blob.assign(12, 0);
			blob[0] = 8;
			blob[1] = 2;
			const uint32_t algorithm = key->second.algorithm, length = uint32_t(secret.size());
			std::memcpy(blob.data() + 4, &algorithm, 4);
			std::memcpy(blob.data() + 8, &length, 4);
			blob.insert(blob.end(), secret.begin(), secret.end());
		} else if (key->second.algorithm && call.u32(2) == 1 && call[1]) {
			// SIMPLEBLOB: BLOBHEADER (type 1, version, algorithm), CALG_RSA_KEYX, then the secret in a PKCS #1 v1.5 encryption block
			// (00 02, nonzero random bytes, 00, the secret) raised to the exchange key's exponent, least significant byte first.
			const auto exchange = crypt->keys.find(call[1]);
			if (exchange == crypt->keys.end() || exchange->second.algorithm || exchange->second.modulus.empty()) {
				call.fail(exchange == crypt->keys.end() ? 6 : 0x80090003U);
				return;
			}
			const size_t length = exchange->second.length;
			const auto sealed = rsa_seal(exchange->second, key->second.secret, call.u32(3) & 0x40);
			if (!sealed) {
				call.fail(0x80090004U);
				return;
			}
			blob.assign(12 + length, 0);
			blob[0] = 1;
			blob[1] = 2;
			const uint32_t algorithm = key->second.algorithm, sealing = 0xa400;
			std::memcpy(blob.data() + 4, &algorithm, 4);
			std::memcpy(blob.data() + 8, &sealing, 4);
			std::copy(sealed->begin(), sealed->end(), blob.begin() + 12);
		} else if (!key->second.algorithm && call.u32(2) == 7 && !call[1] && !key->second.private_blob.empty()) {
			blob = key->second.private_blob;
		} else if (key->second.algorithm || call.u32(2) != 6 || call[1]) {
			call.fail(0x8009000aU);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[5]);
		call.store<uint32_t>(call[5], uint32_t(blob.size()));
		if (!call[4]) {
			call.ret(1);
			return;
		}
		if (capacity < blob.size()) {
			call.fail(234);
			return;
		}
		call.write(call[4], blob);
		call.ret(1);
	});
	// CryptGenKey(provider, algorithm, flags, key): a random session key, as long as the high word of the flags says in bits or as the
	// algorithm's default; key pairs are not generated.
	registry.add("CryptGenKey", 4, [crypt, import_key](ApiCall &call) {
#ifdef RAVEN_OPENSSL
		// A key pair, for exchange (1 or CALG_RSA_KEYX) or for signing (2 or CALG_RSA_SIGN), which stays in the provider's container.
		if (const uint32_t pair = call.u32(1); crypt->providers.contains(call[0]) && (pair == 1 || pair == 2 || pair == 0xa400 || pair == 0x2400)) {
			const uint32_t length = call.u32(2) >> 16 ? call.u32(2) >> 16 : 1024;
			const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> made(length % 16 || length > 16384 ? nullptr : EVP_RSA_gen(size_t(length)), EVP_PKEY_free);
			const auto blob = made ? rsa_private_blob(made.get(), pair == 2 || pair == 0x2400) : std::vector<uint8_t>();
			if (blob.empty())
				call.fail(0x80090009U);
			else
				import_key(call, call[0], blob, 0, call[3]);
			return;
		}
#endif
		const auto *algorithm = session_algorithm(call.u32(1));
		if (!crypt->providers.contains(call[0]) || !algorithm) {
			call.fail(crypt->providers.contains(call[0]) ? 0x80090008U : 6);
			return;
		}
		const size_t length = session_key_length(*algorithm, call.u32(2));
		if (!length) {
			call.fail(0x80090009U);
			return;
		}
		CryptState::Key key{};
		key.algorithm = session_key_algorithm(*algorithm, length);
		key.secret.resize(length);
		for (size_t done = 0; done < length;) {
			const auto got = ::getrandom(key.secret.data() + done, length - done, 0);
			if (got <= 0) {
				call.fail(0x80090020U);
				return;
			}
			done += size_t(got);
		}
		const auto handle = crypt->next++;
		crypt->keys[handle] = std::move(key);
		call.store_pointer(call[3], handle);
		call.ret(1);
	});
	// CryptDeriveKey(provider, algorithm, hash, flags, key): the session key a hash gives, always the same one for the same data.
	registry.add("CryptDeriveKey", 5, [crypt](ApiCall &call) {
		const auto *algorithm = session_algorithm(call.u32(1));
		const auto hash = crypt->hashes.find(call[2]);
		if (!crypt->providers.contains(call[0]) || !algorithm || hash == crypt->hashes.end() || !call[4]) {
			call.fail(!crypt->providers.contains(call[0]) ? 6 : !algorithm ? 0x80090008U : hash == crypt->hashes.end() ? 0x80090002U : 87);
			return;
		}
		const size_t length = session_key_length(*algorithm, call.u32(3));
		const auto fixed = crypt->hash_values.find(call[2]);
		auto value = fixed != crypt->hash_values.end() ? fixed->second : hash->second->clone()->finish();
		CryptState::Key key{};
		key.algorithm = session_key_algorithm(*algorithm, length);
		if (length)
			key.secret = derived_secret(*algorithm, length, std::move(value), crypt->hash_algorithm.at(call[2]));
		if (!length || key.secret.size() != length) {
			call.fail(0x80090009U);
			return;
		}
		const auto handle = crypt->next++;
		crypt->keys[handle] = std::move(key);
		call.store_pointer(call[4], handle);
		call.ret(1);
	});
	registry.add("CryptDuplicateKey", 4, [crypt](ApiCall &call) {
		const auto key = crypt->keys.find(call[0]);
		if (key == crypt->keys.end() || call[1] || call.u32(2)) {
			call.fail(key == crypt->keys.end() ? 6 : 87);
			return;
		}
		auto copy = key->second;
#ifdef RAVEN_OPENSSL
		copy.stream.reset();
#endif
		const auto handle = crypt->next++;
		crypt->keys[handle] = std::move(copy);
		call.store_pointer(call[3], handle);
		call.ret(1);
	});
	// CryptEncrypt(key, hash, final, flags, data, length, capacity) works in place; without data it reports the length the output needs,
	// and a buffer too small for it fails with ERROR_MORE_DATA and that length. Hashing the plain text alongside is not offered.
	registry.add("CryptEncrypt", 7, [crypt](ApiCall &call) {
		const auto key = crypt->keys.find(call[0]);
		if (key == crypt->keys.end() || !call[5]) {
			call.fail(key == crypt->keys.end() ? 6 : 87);
			return;
		}
		if (call[1]) {
			call.fail(0x80090008U);
			return;
		}
		const bool final = call.u32(2) != 0;
		const uint32_t length = call.load<uint32_t>(call[5]);
		// An RSA key encrypts one block as long as the key.
		if (!key->second.algorithm) {
			const uint32_t whole = uint32_t(key->second.length);
			if (!call[4] || call.u32(6) < whole) {
				call.store<uint32_t>(call[5], whole);
				if (call[4])
					call.fail(234);
				else
					call.ret(1);
				return;
			}
			const auto sealed = rsa_seal(key->second, call.read(call[4], length), call.u32(3) & 0x40);
			if (!sealed) {
				call.fail(0x80090004U);
				return;
			}
			call.write(call[4], *sealed);
			call.store<uint32_t>(call[5], whole);
			call.ret(1);
			return;
		}
		const size_t block = session_algorithm(key->second.algorithm)->block;
		const size_t needed = final && block && key->second.mode != 4 ? (length / block + 1) * block : length;
		if (!call[4]) {
			call.store<uint32_t>(call[5], uint32_t(needed));
			call.ret(1);
			return;
		}
		if (call.u32(6) < needed) {
			call.store<uint32_t>(call[5], uint32_t(needed));
			call.fail(234);
			return;
		}
		const auto out = session_crypt(key->second, call.read(call[4], length), final, true);
		if (!out) {
			call.fail(0x80090005U);
			return;
		}
		call.write(call[4], *out);
		call.store<uint32_t>(call[5], uint32_t(out->size()));
		call.ret(1);
	});
	// CryptDecrypt(key, hash, final, flags, data, length) works in place and leaves the length of the plain text; bad padding is NTE_BAD_DATA.
	registry.add("CryptDecrypt", 6, [crypt](ApiCall &call) {
		const auto key = crypt->keys.find(call[0]);
		if (key == crypt->keys.end() || !call[5]) {
			call.fail(key == crypt->keys.end() ? 6 : 87);
			return;
		}
		if (call[1]) {
			call.fail(0x80090008U);
			return;
		}
		const auto data = call.read(call[4], call.load<uint32_t>(call[5]));
		if (!key->second.algorithm && key->second.secret_exponent.empty()) {
			call.fail(0x8009000dU);
			return;
		}
		const auto out = key->second.algorithm ? session_crypt(key->second, data, call.u32(2) != 0, false) : rsa_open(key->second, data, call.u32(3) & 0x40);
		if (!out) {
			call.fail(0x80090005U);
			return;
		}
		call.write(call[4], *out);
		call.store<uint32_t>(call[5], uint32_t(out->size()));
		call.ret(1);
	});
	// The parameters of a session key: KP_IV, KP_MODE and KP_MODE_BITS can be set; those and KP_PADDING (PKCS #5), KP_ALGID, KP_BLOCKLEN
	// and KP_KEYLEN (in bits) and KP_PERMISSIONS (all granted) can be read.
	registry.add("CryptSetKeyParam", 4, [crypt](ApiCall &call) {
		const auto key = crypt->keys.find(call[0]);
		if (key == crypt->keys.end() || !key->second.algorithm || !call[2]) {
			call.fail(key == crypt->keys.end() ? 6 : 87);
			return;
		}
		auto &state = key->second;
		const size_t block = session_algorithm(state.algorithm)->block;
		switch (call.u32(1)) {
		case 1:
			state.iv = call.read(call[2], block);
			state.chained.clear();
			break;
		case 3:
			if (call.load<uint32_t>(call[2]) != 1) {
				call.fail(0x80090009U);
				return;
			}
			break;
		case 4: {
			const uint32_t mode = call.load<uint32_t>(call[2]);
			if (!block || (mode != 1 && mode != 2 && mode != 4)) {
				call.fail(0x80090009U);
				return;
			}
			state.mode = mode;
			state.chained.clear();
			break;
		}
		case 5:
			state.mode_bits = call.load<uint32_t>(call[2]);
			if (state.mode_bits != 8 && state.mode_bits != block * 8) {
				state.mode_bits = 8;
				call.fail(0x80090009U);
				return;
			}
			break;
		default:
			call.fail(0x80090009U);
			return;
		}
		call.ret(1);
	});
	registry.add("CryptGetKeyParam", 5, [crypt](ApiCall &call) {
		const auto key = crypt->keys.find(call[0]);
		if (key == crypt->keys.end() || !call[3]) {
			call.fail(key == crypt->keys.end() ? 6 : 87);
			return;
		}
		const auto &state = key->second;
		const size_t block = state.algorithm ? session_algorithm(state.algorithm)->block : 0;
		std::vector<uint8_t> value;
		const auto dword = [&](uint32_t number) {
			value.resize(4);
			std::memcpy(value.data(), &number, 4);
		};
		switch (call.u32(1)) {
		case 1:
			value = state.iv;
			value.resize(block);
			break;
		case 3: dword(1); break;
		case 4: dword(state.mode); break;
		case 5: dword(state.mode_bits); break;
		case 6: dword(0x3f); break;
		case 7: dword(state.algorithm ? state.algorithm : state.pair_algorithm); break;
		case 8: dword(uint32_t(state.algorithm ? block * 8 : state.length * 8)); break;
		case 9: dword(uint32_t(state.algorithm ? state.secret.size() * 8 : state.length * 8)); break;
		default:
			call.fail(0x80090009U);
			return;
		}
		if (!state.algorithm && (call.u32(1) < 6 || call.u32(1) > 9)) {
			call.fail(0x80090009U);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		call.store<uint32_t>(call[3], uint32_t(value.size()));
		if (!call[2]) {
			call.ret(1);
			return;
		}
		if (capacity < value.size()) {
			call.fail(234);
			return;
		}
		call.write(call[2], value);
		call.ret(1);
	});
	registry.add("CryptDestroyKey", 1, [crypt](ApiCall &call) {
		if (!crypt->keys.erase(call[0]))
			call.fail(6);
		else
			call.ret(1);
	});
	// A PKCS #1 v1.5 signature of the hash, least significant byte first as CryptoAPI writes it; CRYPT_NOHASHOID signs the bare digest.
	const auto verify_signature = [crypt](ApiCall &call) {
		const auto hash = crypt->hashes.find(call[0]);
		const auto key = crypt->keys.find(call[3]);
		if (hash == crypt->hashes.end() || key == crypt->keys.end()) {
			call.fail(6);
			return;
		}
		const auto signature = call.read(call[1], call.u32(2));
		if (signature.size() != key->second.length) {
			call.fail(0x80090006U);
			return;
		}
		const auto message = power_mod(words_from_bytes(signature), key->second.exponent, key->second.modulus);
		std::vector<uint8_t> encoded(key->second.length);
		for (size_t at = 0; at < encoded.size(); ++at)
			encoded[encoded.size() - 1 - at] = uint8_t(message[at / 4] >> (at % 4 * 8));
		const auto fixed = crypt->hash_values.find(call[0]);
		const auto digest = fixed != crypt->hash_values.end() ? fixed->second : hash->second->clone()->finish();
		auto expected = (call.u32(5) & 1) ? std::vector<uint8_t>() : digest_info(digest.size());
		expected.insert(expected.end(), digest.begin(), digest.end());
		bool valid = encoded.size() >= expected.size() + 11 && encoded[0] == 0 && encoded[1] == 1;
		const size_t separator = encoded.size() - expected.size() - 1;
		for (size_t at = 2; valid && at < separator; ++at)
			valid = encoded[at] == 0xff;
		valid = valid && encoded[separator] == 0 && std::equal(expected.begin(), expected.end(), encoded.begin() + separator + 1);
		if (!valid) {
			call.fail(0x80090006U);
			return;
		}
		call.ret(1);
	};
	registry.add("CryptVerifySignatureW", 6, verify_signature);
	registry.add("CryptVerifySignatureA", 6, verify_signature);
	// CryptGetUserKey(provider, key spec, key): the key pair the provider holds for that use.
	registry.add("CryptGetUserKey", 3, [crypt](ApiCall &call) {
		const auto found = crypt->user_keys.find({call[0], call.u32(1)});
		if (!crypt->providers.contains(call[0]) || found == crypt->user_keys.end()) {
			call.fail(crypt->providers.contains(call[0]) ? 0x8009000dU : 6);
			return;
		}
		// The handle is a copy of the pair the program may destroy on its own.
		const auto handle = crypt->next++;
		crypt->keys[handle] = found->second;
		call.store_pointer(call[2], handle);
		call.ret(1);
	});
	// CryptSignHash(hash, key spec, description, flags, signature, length): the PKCS #1 v1.5 signature with the private key of the
	// provider the hash came from, least significant byte first; a null buffer asks for the length.
	const auto sign_hash = [crypt](ApiCall &call) {
		const auto hash = crypt->hashes.find(call[0]);
		const auto provider = crypt->hash_provider.find(call[0]);
		if (hash == crypt->hashes.end() || provider == crypt->hash_provider.end()) {
			call.fail(6);
			return;
		}
		const auto key = crypt->user_keys.find({provider->second, call.u32(1)});
		if (key == crypt->user_keys.end() || key->second.secret_exponent.empty()) {
			call.fail(0x8009000dU);
			return;
		}
		const size_t length = key->second.length;
		const uint32_t capacity = call.load<uint32_t>(call[5]);
		call.store<uint32_t>(call[5], uint32_t(length));
		if (!call[4]) {
			call.ret(1);
			return;
		}
		if (capacity < length) {
			call.fail(234);
			return;
		}
		const auto fixed = crypt->hash_values.find(call[0]);
		const auto digest = fixed != crypt->hash_values.end() ? fixed->second : hash->second->clone()->finish();
		auto message = (call.u32(3) & 1) ? std::vector<uint8_t>() : digest_info(digest.size());
		message.insert(message.end(), digest.begin(), digest.end());
		if (message.size() + 11 > length) {
			call.fail(0x80090004U);
			return;
		}
		// 00 01, ff bytes, 00, the message, most significant byte first; reversed into the order the arithmetic reads.
		std::vector<uint8_t> encoded(length, 0xff);
		encoded[0] = 0;
		encoded[1] = 1;
		encoded[length - message.size() - 1] = 0;
		std::copy(message.begin(), message.end(), encoded.end() - std::ptrdiff_t(message.size()));
		std::reverse(encoded.begin(), encoded.end());
		const auto signature = power_mod(words_from_bytes(encoded), key->second.secret_exponent, key->second.modulus);
		std::vector<uint8_t> bytes(length);
		for (size_t at = 0; at < length; ++at)
			bytes[at] = uint8_t(signature[at / 4] >> (at % 4 * 8));
		call.write(call[4], bytes);
		call.ret(1);
	};
	registry.add("CryptSignHashW", 6, sign_hash);
	registry.add("CryptSignHashA", 6, sign_hash);
	// RavenIdentifiers(count): the object identifiers the system knows, one CRYPT_OID_INFO after the other. The table is written once into the
	// program's memory and stays there, as programs keep pointers to its entries.
	const auto oid_entries = object_identifiers();
	auto oid_table = std::make_shared<uint64_t>(0);
	registry.add("RavenIdentifiers", 1, [oid_table, oid_entries, &context](ApiCall &call) {
		const size_t width = call.pointer_width();
		// cbSize, pszOID, pwszName, dwGroupId, Algid, ExtraInfo (cbData, pbData), pwszCNGAlgid, pwszCNGExtraAlgid.
		const size_t oid_at = width, name_at = 2 * width, group_at = 3 * width, algorithm_at = group_at + 4, extra_size_at = group_at + 8,
			extra_at = width == 8 ? 40 : 24, cng_at = extra_at + width, cng_extra_at = cng_at + width, entry_size = cng_extra_at + width;
		constexpr size_t text_room = 64;
		const size_t count = oid_entries.size(), strings_at = count * entry_size;
		if (!*oid_table) {
			const uint64_t base = context.allocator.allocate(strings_at + count * (text_room * 7), true);
			if (!base) {
				call.ret(0);
				return;
			}
			for (size_t index = 0; index < count; ++index) {
				const auto &item = oid_entries[index];
				const uint64_t entry = base + index * entry_size, text = base + strings_at + index * text_room * 7;
				call.store<uint32_t>(entry, uint32_t(entry_size));
				call.put_narrow(text, item.oid, text_room);
				call.store_pointer(entry + oid_at, text);
				call.put_wide(text + text_room, item.name, text_room);
				call.store_pointer(entry + name_at, text + text_room);
				call.store<uint32_t>(entry + group_at, item.group);
				call.store<uint32_t>(entry + algorithm_at, item.algorithm);
				if (item.extra) {
					call.store<uint32_t>(text + text_room * 3, item.extra);
					call.store<uint32_t>(entry + extra_size_at, 4);
					call.store_pointer(entry + extra_at, text + text_room * 3);
				}
				call.put_wide(text + text_room * 4, item.cng, text_room);
				call.store_pointer(entry + cng_at, text + text_room * 4);
				call.put_wide(text + text_room * 5 + text_room / 2, item.cng_extra, text_room);
				call.store_pointer(entry + cng_extra_at, text + text_room * 5 + text_room / 2);
			}
			*oid_table = base;
		}
		call.store<uint32_t>(call[0], uint32_t(count));
		call.ret(*oid_table);
	});
	// The providers CryptAcquireContext opens for each type when it is given no name: the base RSA provider and the AES one.
	registry.add("CryptGetDefaultProviderW", 5, [](ApiCall &call) {
		const uint32_t type = call.u32(0);
		const std::u16string name = type == 1 ? u"Microsoft Base Cryptographic Provider v1.0" : type == 24 ?
			u"Microsoft Enhanced RSA and AES Cryptographic Provider" : u"";
		if (name.empty() || call[1] || !call[4]) {
			call.fail(name.empty() ? 0x80090017U : 87);
			return;
		}
		const uint32_t needed = uint32_t(name.size() + 1) * 2, capacity = call.load<uint32_t>(call[4]);
		call.store<uint32_t>(call[4], needed);
		if (!call[3]) {
			call.ret(1);
			return;
		}
		if (capacity < needed) {
			call.fail(234);
			return;
		}
		call.put_wide(call[3], name, name.size() + 1);
		call.ret(1);
	});
	// FIPS mode is off, as on a Windows that has not been told to enforce it.
	registry.add("BCryptGetFipsAlgorithmMode", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.ret(0xc000000dU);
			return;
		}
		call.store<uint8_t>(call[0], 0);
		call.ret(0);
	});
	// CryptSetProvParam(provider, parameter, data, flags). PP_CLIENT_HWND names the window a provider's prompts belong to, process wide,
	// so it needs no provider; the software provider here prompts for nothing, so the window is accepted and kept by no one. A keyset's
	// security descriptor, a prompt string and the PINs of a smart card provider are accepted the same way for an open provider. Any
	// other parameter is one the provider does not have: NTE_BAD_TYPE.
	registry.add("CryptSetProvParam", 4, [crypt](ApiCall &call) {
		const uint32_t parameter = call.u32(1);
		if (parameter == 1) {
			if (!call[2]) {
				call.fail(87);
				return;
			}
			call.ret(1);
			return;
		}
		if (!crypt->providers.contains(call[0])) {
			call.fail(0x80090001U);
			return;
		}
		if (parameter == 8 || parameter == 21 || parameter == 32 || parameter == 33 || parameter == 44) {
			call.ret(1);
			return;
		}
		call.fail(0x8009000aU);
	});
	// CryptGetProvParam(provider, parameter, data, length, flags): the algorithms the provider offers, one per call from CRYPT_FIRST on
	// (PP_ENUMALGS as PROV_ENUMALGS, PP_ENUMALGS_EX as PROV_ENUMALGS_EX) until ERROR_NO_MORE_ITEMS, and its name, version, kind and key
	// pairs. Without a buffer the length needed.
	registry.add("CryptGetProvParam", 5, [crypt](ApiCall &call) {
		if (!crypt->providers.contains(call[0]) || !call[3]) {
			call.fail(call[3] ? 6 : 87);
			return;
		}
		struct Algorithm {
			uint32_t id, length, minimum, maximum, protocols;
			const char *name, *long_name;
		};
		static constexpr Algorithm algorithms[] = {{0x6602, 128, 40, 128, 0, "RC2", "RSA Data Security's RC2"},
			{0x6801, 128, 40, 128, 0, "RC4", "RSA Data Security's RC4"}, {0x6601, 56, 56, 56, 1, "DES", "Data Encryption Standard (DES)"},
			{0x6609, 112, 112, 112, 0, "3DES TWO KEY", "Two Key Triple DES"}, {0x6603, 168, 168, 168, 0, "3DES", "Three Key Triple DES"},
			{0x8004, 160, 160, 160, 0x30, "SHA-1", "Secure Hash Algorithm (SHA-1)"}, {0x8003, 128, 128, 128, 0x30, "MD5", "Message Digest 5 (MD5)"},
			{0x800c, 256, 256, 256, 0, "SHA-256", "Secure Hash Algorithm (SHA-256)"}, {0x800d, 384, 384, 384, 0, "SHA-384", "Secure Hash Algorithm (SHA-384)"},
			{0x800e, 512, 512, 512, 0, "SHA-512", "Secure Hash Algorithm (SHA-512)"}, {0x2400, 1024, 384, 16384, 0x30, "RSA_SIGN", "RSA Signature"},
			{0xa400, 1024, 384, 16384, 0x30, "RSA_KEYX", "RSA Key Exchange"}, {0x660e, 128, 128, 128, 0, "AES 128", "Advanced Encryption Standard (AES) 128 bit"},
			{0x660f, 192, 192, 192, 0, "AES 192", "Advanced Encryption Standard (AES) 192 bit"},
			{0x6610, 256, 256, 256, 0, "AES 256", "Advanced Encryption Standard (AES) 256 bit"}};
		std::vector<uint8_t> value;
		const auto put = [&](size_t at, uint32_t word) { std::memcpy(value.data() + at, &word, 4); };
		const auto text = [&](size_t at, const char *name, size_t capacity) {
			std::memcpy(value.data() + at, name, std::min(std::strlen(name) + 1, capacity));
		};
		const uint32_t parameter = call.u32(1);
		if (parameter == 1 || parameter == 22) {
			auto &position = crypt->enumeration[call[0]];
			if (call.u32(4) & 1)
				position = 0;
			if (position >= std::size(algorithms)) {
				call.fail(259);
				return;
			}
			const auto &algorithm = algorithms[position];
			if (parameter == 1) {
				value.assign(32, 0);
				put(0, algorithm.id); put(4, algorithm.length); put(8, uint32_t(std::strlen(algorithm.name) + 1));
				text(12, algorithm.name, 20);
			} else {
				value.assign(88, 0);
				put(0, algorithm.id); put(4, algorithm.length); put(8, algorithm.minimum); put(12, algorithm.maximum);
				put(16, algorithm.protocols); put(20, uint32_t(std::strlen(algorithm.name) + 1)); text(24, algorithm.name, 20);
				put(44, uint32_t(std::strlen(algorithm.long_name) + 1)); text(48, algorithm.long_name, 40);
			}
			if (call[2])
				++position;
		} else if (parameter == 4) {
			const std::string name = "Microsoft Enhanced RSA and AES Cryptographic Provider";
			value.assign(name.begin(), name.end());
			value.push_back(0);
		} else if (parameter == 6 || parameter == 36) {
			const auto container = crypt->container_of.find(call[0]);
			const auto name = container == crypt->container_of.end() ? std::string() : to_ansi(container->second.name, system_ansi_page());
			value.assign(name.c_str(), name.c_str() + name.size() + 1);
		} else if (parameter == 2) {
			const auto container = crypt->container_of.find(call[0]);
			const auto names = crypt->containers.names(container != crypt->container_of.end() ? container->second.machine : (call.u32(4) & 0x20) != 0);
			auto &position = crypt->container_enumeration[call[0]];
			if (call.u32(4) & 1)
				position = 0;
			if (position >= names.size()) {
				call.fail(259);
				return;
			}
			// Without a buffer the room for the longest name.
			auto name = to_ansi(names[position], system_ansi_page());
			for (size_t index = position; !call[2] && index < names.size(); ++index)
				name.resize(std::max(name.size(), names[index].size()));
			value.assign(name.c_str(), name.c_str() + name.size() + 1);
			if (call[2] && call.load<uint32_t>(call[3]) >= value.size())
				++position;
		} else if (parameter == 3 || parameter == 5 || parameter == 16 || parameter == 39) {
			value.assign(4, 0);
			put(0, parameter == 3 ? 2 : parameter == 5 ? 0x200 : parameter == 16 ? 24 : 3);
		} else {
			call.fail(0x80090009U);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		call.store<uint32_t>(call[3], uint32_t(value.size()));
		if (!call[2]) {
			call.ret(1);
			return;
		}
		if (capacity < value.size()) {
			call.fail(234);
			return;
		}
		call.write(call[2], value);
		call.ret(1);
	});
	registry.add("CryptDestroyHash", 1, [crypt](ApiCall &call) {
		crypt->hash_values.erase(call[0]);
		crypt->hash_provider.erase(call[0]);
		crypt->hash_algorithm.erase(call[0]);
		call.ret(crypt->hashes.erase(call[0]) ? 1 : 0);
	});
	// HP_HASHVAL gives a hash the value a program computed itself, as long as the algorithm's; other parameters are not supported.
	registry.add("CryptSetHashParam", 4, [crypt](ApiCall &call) {
		const auto found = crypt->hashes.find(call[0]);
		if (found == crypt->hashes.end()) {
			call.fail(6);
			return;
		}
		if (call.u32(1) != 2) {
			call.fail(0x80090008U);
			return;
		}
		if (!call[2]) {
			call.fail(87);
			return;
		}
		crypt->hash_values[call[0]] = call.read(call[2], found->second->size());
		call.ret(1);
	});
}

}
