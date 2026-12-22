#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The structures CryptEncodeObject and CryptDecodeObject turn into their ASN.1 encoding and back. Each is described once, as the fields
// of the structure in the order both sides have them, and the same description serves the two directions.

namespace raven {

// A structure as it lies in a program's memory, with what it points at after it.
class StructureImage {
public:
	std::vector<uint8_t> bytes;
	// A place for so many bytes, aligned for any field.
	size_t reserve(size_t size);
	void put(size_t at, const void *value, size_t size);
	void point(size_t at, size_t target) { links.push_back({at, target}); }
	// The bytes for a block at an address, in a program with pointers of that width.
	std::vector<uint8_t> placed(uint64_t address, size_t width) const;

private:
	std::vector<std::pair<size_t, size_t>> links;
};

// The numbers of an RSA key as PKCS #1 lists them, for the blobs that hold them another way: a DWORD, and a CRYPT_UINT_BLOB for the modulus,
// the two exponents, the primes, their exponents and the coefficient. The public key alone has the form of X509_DH_PARAMETERS.
constexpr uint32_t rsa_private_numbers = 0x10000, rsa_public_numbers = 47;

using ReadMemory = std::function<std::vector<uint8_t>(uint64_t address, size_t size)>;

// The number of the structure an extension or an attribute with that identifier holds, 0 for one that is not known.
uint32_t structure_of(std::string_view identifier);
bool has_structure(uint32_t type);

// A signature lies in memory with its last byte first unless the caller wants it as it is.
std::optional<std::vector<uint8_t>> encode_structure(uint32_t type, uint64_t address, size_t width, bool keep_signature, const ReadMemory &read);
std::optional<StructureImage> decode_structure(uint32_t type, const std::vector<uint8_t> &encoded, size_t width, bool keep_signature);

// A structure decoded for the host itself, with pointers of 8 bytes that are offsets in it.
class HostStructure {
public:
	explicit HostStructure(const StructureImage &image) : bytes(image.placed(0, 8)) {}
	uint32_t number(size_t at) const { return uint32_t(load(at, 4)); }
	size_t pointer(size_t at) const { return size_t(load(at, 8)); }
	// What a blob with its size there holds.
	std::vector<uint8_t> blob(size_t at) const { return read(pointer(at + 8), number(at)); }
	std::string narrow(size_t at) const;
	std::u16string wide(size_t at) const;
	std::vector<uint8_t> read(uint64_t at, size_t size) const;

private:
	uint64_t load(size_t at, size_t size) const;
	std::vector<uint8_t> bytes;
};

// The content of an object identifier, and its text; empty for one that is none.
std::vector<uint8_t> identifier_content(std::string_view text);
std::string identifier_text(const std::vector<uint8_t> &content);
// Where the text can only hold letters, digits and a few signs a name is a PrintableString, and UTF-8 otherwise.
bool printable(std::u16string_view text);

}
