#include "key_files.h"

#include <iostream>
#include <stdexcept>

#include <openssl/rsa.h>

using namespace raven;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

int main()
{
	EVP_PKEY *key = EVP_RSA_gen(1024);
	try {
		check(key != nullptr, "no key was made");
		const auto plain = write_pkcs8(key, std::nullopt);
		const auto read = read_pkcs8(plain, std::nullopt);
		check(!plain.empty() && read.key && EVP_PKEY_eq(read.key, key) == 1 && !read.signs, "the plain file gives another key");
		EVP_PKEY_free(read.key);
		const auto sealed = write_pkcs8(key, KeySeal{"open", {1, 2, 3, 4, 5, 6, 7, 8}, 1000});
		const auto opened = read_pkcs8(sealed, "open");
		check(!sealed.empty() && opened.key && EVP_PKEY_eq(opened.key, key) == 1, "the sealed file gives another key");
		EVP_PKEY_free(opened.key);
		const auto wrong = read_pkcs8(sealed, "shut"), without = read_pkcs8(sealed, std::nullopt);
		check(!wrong.key && wrong.locked && !without.key && without.locked, "the sealed file opened with another password");
		check(!read_pkcs8({1, 2, 3}, std::nullopt).key, "a file of three bytes gave a key");
		// A whole key of 32 bits: exponent, modulus, two primes, two exponents, the coefficient and the private exponent.
		const std::vector<uint8_t> cng{'R', 'S', 'A', '3', 32, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 1, 10, 11, 12, 13, 20, 21, 30, 31, 40, 41, 50, 51, 60, 61, 70, 71, 72, 73};
		const auto capi = capi_blob(cng);
		check(capi.size() == 20 + 4 + 10 + 4 && capi[0] == 7 && capi[8] == 'R' && capi[11] == '2' && capi[16] == 1 && capi[18] == 1, "the header is not CryptoAPI's");
		check(capi[20] == 13 && capi[24] == 21 && capi[34] == 73, "the numbers do not start with their least significant byte");
		check(cng_blob(capi) == cng, "the blob does not come back as it was");
		check(capi_blob({1, 2}).empty() && cng_blob({7, 2}).empty(), "a short blob was taken");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		EVP_PKEY_free(key);
		return 1;
	}
	EVP_PKEY_free(key);
}
