#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace raven {

// An object identifier as CRYPT_OID_INFO describes it: its name, its group (1 hashes, 2 ciphers, 3 public keys, 4 signatures, 5 attributes
// of names, 6 extensions, 7 uses of a key), its ALG_ID, a signature's public key algorithm or the length
// of a cipher's keys in bits, and the CNG names.
struct ObjectIdentifier {
	const char *oid;
	std::u16string_view name;
	uint32_t group, algorithm, extra;
	std::u16string_view cng, cng_extra;
};

std::span<const ObjectIdentifier> object_identifiers();
// The first entry of a group, or of any with 0; null when there is none.
const ObjectIdentifier *find_identifier(std::string_view oid, uint32_t group);

}
