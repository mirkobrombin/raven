#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace raven {

class NativeRegistry;

// The key containers of CryptoAPI: named places in the registry of the prefix, of the user or of the machine, for a pair to exchange keys
// with (1) and one to sign with (2). A pair is a PRIVATEKEYBLOB sealed as protected data is, so it opens in later runs of this prefix alone.
struct KeyContainer {
	bool machine = false;
	std::u16string name;
};

class KeyContainers {
public:
	explicit KeyContainers(NativeRegistry &hive) : hive(hive) {}
	bool exists(const KeyContainer &container) const;
	bool create(const KeyContainer &container);
	void erase(const KeyContainer &container);
	void keep(const KeyContainer &container, uint32_t use, const std::vector<uint8_t> &blob);
	std::map<uint32_t, std::vector<uint8_t>> pairs(const KeyContainer &container) const;
	std::vector<std::u16string> names(bool machine) const;

private:
	NativeRegistry &hive;
};

}
