#include "key_containers.h"

#include "protected_data.h"
#include "registry.h"

#include <algorithm>

namespace raven {

namespace {

const std::u16string containers_path = u"Software\\Raven\\KeyContainers";

uint64_t root_of(bool machine) { return machine ? 0x80000002 : 0x80000001; }

std::u16string value_name(uint32_t use) { return use == 1 ? u"Exchange" : u"Signature"; }

// A name is a key of its own, so what would divide it is written in another way.
std::u16string key_path(const std::u16string &name)
{
	std::u16string path = containers_path + u'\\';
	for (const char16_t character : name)
		if (character == u'\\')
			path += u"%5C";
		else if (character == u'%')
			path += u"%25";
		else
			path += character;
	return path;
}

}

bool KeyContainers::exists(const KeyContainer &container) const
{
	uint64_t key = 0;
	if (hive.open(root_of(container.machine), key_path(container.name), key))
		return false;
	hive.close(key);
	return true;
}

bool KeyContainers::create(const KeyContainer &container)
{
	uint64_t key = 0;
	uint32_t disposition = 0;
	if (hive.create(root_of(container.machine), key_path(container.name), key, disposition))
		return false;
	hive.close(key);
	return true;
}

void KeyContainers::erase(const KeyContainer &container)
{
	hive.remove_tree(root_of(container.machine), key_path(container.name));
}

void KeyContainers::keep(const KeyContainer &container, uint32_t use, const std::vector<uint8_t> &blob)
{
	const auto sealed = seal_data(blob, {});
	uint64_t key = 0;
	uint32_t disposition = 0;
	if (sealed.empty() || hive.create(root_of(container.machine), key_path(container.name), key, disposition))
		return;
	hive.set(key, value_name(use), 3, sealed);
	hive.close(key);
}

std::map<uint32_t, std::vector<uint8_t>> KeyContainers::pairs(const KeyContainer &container) const
{
	std::map<uint32_t, std::vector<uint8_t>> found;
	uint64_t key = 0;
	if (hive.open(root_of(container.machine), key_path(container.name), key))
		return found;
	for (const uint32_t use : {1U, 2U}) {
		uint32_t type = 0;
		std::vector<uint8_t> sealed;
		if (!hive.query(key, value_name(use), type, sealed))
			if (auto blob = open_data(sealed, {}))
				found[use] = std::move(*blob);
	}
	hive.close(key);
	return found;
}

std::vector<std::u16string> KeyContainers::names(bool machine) const
{
	std::vector<std::u16string> found;
	uint64_t key = 0;
	if (hive.open(root_of(machine), containers_path, key))
		return found;
	std::u16string name;
	for (uint32_t index = 0; !hive.enum_key(key, index, name); ++index) {
		for (const auto &[written, character] : {std::pair<std::u16string_view, char16_t>{u"%5C", u'\\'}, {u"%25", u'%'}})
			for (size_t at = 0; (at = name.find(written, at)) != name.npos; ++at)
				name.replace(at, written.size(), 1, character);
		found.push_back(name);
	}
	hive.close(key);
	return found;
}

}
