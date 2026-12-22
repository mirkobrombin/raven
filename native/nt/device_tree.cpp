#include "device_tree.h"

#include "hid_report.h"
#include "text.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>

namespace raven {

namespace {

namespace fs = std::filesystem;

constexpr Guid windows_class(uint8_t number)
{
	return {number, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18};
}

const std::vector<SetupClass> &setup_classes()
{
	static const std::vector<SetupClass> classes{{u"System", windows_class(0x7d)}, {u"Computer", windows_class(0x66)}, {u"DiskDrive", windows_class(0x67)},
		{u"Display", windows_class(0x68)}, {u"HDC", windows_class(0x6a)}, {u"Keyboard", windows_class(0x6b)}, {u"Media", windows_class(0x6c)},
		{u"Monitor", windows_class(0x6e)}, {u"Mouse", windows_class(0x6f)}, {u"Net", windows_class(0x72)}, {u"Ports", windows_class(0x78)},
		{u"SCSIAdapter", windows_class(0x7b)},
		{u"HIDClass", {0xa0, 0x17, 0x5a, 0x74, 0xd3, 0x74, 0xd0, 0x11, 0xb6, 0xfe, 0x00, 0xa0, 0xc9, 0x0f, 0x57, 0xda}},
		{u"USB", {0x60, 0x9e, 0xfc, 0x36, 0x65, 0xc4, 0xcf, 0x11, 0x80, 0x56, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
		{u"Processor", {0xc3, 0x7d, 0x12, 0x50, 0x36, 0x0f, 0x5e, 0x41, 0xa6, 0xcc, 0x4c, 0xb3, 0xbe, 0x91, 0x0b, 0x65}},
		{u"AudioEndpoint", {0x18, 0xe1, 0xfc, 0xc1, 0xdf, 0xa7, 0x7a, 0x4a, 0xb9, 0xe5, 0x2e, 0x7c, 0x76, 0x4e, 0x8b, 0x52}}};
	return classes;
}

std::u16string lowered(std::u16string_view text)
{
	std::u16string lower(text);
	for (auto &letter : lower)
		if (letter >= u'A' && letter <= u'Z')
			letter = char16_t(letter + 32);
	return lower;
}

std::string first_line(const fs::path &path)
{
	std::ifstream file(path);
	std::string line;
	std::getline(file, line);
	while (!line.empty() && line.back() <= ' ')
		line.pop_back();
	return line;
}

uint32_t number_in(const fs::path &path)
{
	const auto line = first_line(path);
	return uint32_t(std::strtoul(line.c_str(), nullptr, 16));
}

std::u16string hexadecimal(uint32_t value, size_t digits)
{
	std::u16string text;
	for (size_t digit = digits; digit--;)
		text += u"0123456789ABCDEF"[value >> digit * 4 & 15];
	return text;
}

std::vector<fs::path> entries(const fs::path &directory)
{
	std::error_code error;
	std::vector<fs::path> found;
	for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error))
		found.push_back(entry->path());
	std::sort(found.begin(), found.end());
	return found;
}

// The names of makers and of their devices, from the list every distribution has: a line for a maker, and a line after a tab for each of its
// devices.
class PciNames {
public:
	using Identity = std::pair<uint16_t, uint16_t>;
	// The names of these devices, taken in one reading of the list, which has tens of thousands of lines.
	PciNames(const std::vector<fs::path> &lists, const std::set<Identity> &wanted)
	{
		std::ifstream file;
		for (const auto &list : lists)
			if (file.open(list); file.is_open())
				break;
		std::set<uint16_t> makers;
		for (const auto &[vendor, device] : wanted)
			makers.insert(vendor);
		uint16_t vendor = 0;
		std::string maker;
		for (std::string line; std::getline(file, line);) {
			// Classes of devices, "C 03", come after the last maker.
			if (line.starts_with("C "))
				break;
			if (line.empty() || line[0] == '#' || (line[0] == '\t' && (maker.empty() || line.size() <= 7 || line[1] == '\t')))
				continue;
			const auto number = uint16_t(std::strtoul(line.c_str() + (line[0] == '\t'), nullptr, 16));
			if (line[0] == '\t') {
				if (wanted.contains({vendor, number}))
					names[{vendor, number}].second = line.substr(7);
				continue;
			}
			vendor = number;
			maker = line.size() > 6 && makers.contains(vendor) ? line.substr(6) : std::string();
			if (!maker.empty())
				for (const auto &identity : wanted)
					if (identity.first == vendor)
						names[identity].first = maker;
		}
	}
	// The maker's name and the device's, empty when the list does not have them.
	std::pair<std::string, std::string> find(Identity identity) const
	{
		const auto found = names.find(identity);
		return found == names.end() ? std::pair<std::string, std::string>() : found->second;
	}

private:
	std::map<Identity, std::pair<std::string, std::string>> names;
};

const PciNames &pci_names(const std::vector<fs::path> &lists, const std::set<PciNames::Identity> &wanted)
{
	// The devices of a computer hardly change, so the list is read again only when they do.
	static std::mutex guard;
	static std::map<std::pair<std::vector<fs::path>, std::set<PciNames::Identity>>, PciNames> known;
	const std::lock_guard hold(guard);
	const auto found = known.find({lists, wanted});
	return found != known.end() ? found->second : known.try_emplace({lists, wanted}, lists, wanted).first->second;
}

std::u16string interface_path(std::u16string_view instance, const Guid &guid)
{
	std::u16string path = u"\\\\?\\";
	for (const auto letter : instance)
		path += letter == u'\\' ? u'#' : letter;
	return path + u"#" + guid_text(guid);
}

struct PciKind {
	uint32_t mask, value;
	std::u16string_view setup, description;
};

const PciKind &pci_kind(uint32_t code)
{
	static const PciKind kinds[] = {{0xff0000, 0x030000, u"Display", u"Display adapter"}, {0xff0000, 0x020000, u"Net", u"Network controller"},
		{0xff0000, 0x040000, u"Media", u"Audio device"}, {0xffff00, 0x0c0300, u"USB", u"USB host controller"}, {0xffff00, 0x010800, u"SCSIAdapter", u"NVM Express controller"},
		{0xff0000, 0x010000, u"HDC", u"Storage controller"}, {0xffff00, 0x060400, u"System", u"PCI-to-PCI bridge"}, {0, 0, u"System", u"PCI device"}};
	// The last kind takes every code.
	return *std::find_if(std::begin(kinds), std::end(kinds), [&](const auto &kind) { return (code & kind.mask) == kind.value; });
}

void add_pci_devices(std::vector<HostDevice> &tree, const DeviceSources &sources)
{
	const auto directories = entries(sources.sys / "bus/pci/devices");
	std::set<PciNames::Identity> identities;
	for (const auto &directory : directories)
		identities.emplace(uint16_t(number_in(directory / "vendor")), uint16_t(number_in(directory / "device")));
	const auto &names = pci_names(sources.names, identities);
	std::vector<std::pair<bool, HostDevice>> found;
	for (const auto &directory : directories) {
		unsigned domain = 0, bus = 0, slot = 0, function = 0;
		if (std::sscanf(directory.filename().c_str(), "%x:%x:%x.%x", &domain, &bus, &slot, &function) != 4)
			continue;
		const auto vendor = uint16_t(number_in(directory / "vendor")), number = uint16_t(number_in(directory / "device"));
		const uint32_t code = number_in(directory / "class"), revision = number_in(directory / "revision");
		const auto &kind = pci_kind(code);
		const auto subsystem = hexadecimal(number_in(directory / "subsystem_device"), 4) + hexadecimal(number_in(directory / "subsystem_vendor"), 4);
		const auto [maker, name] = names.find({vendor, number});
		HostDevice device;
		device.setup = &setup_class(kind.setup);
		const auto base = u"PCI\\VEN_" + hexadecimal(vendor, 4) + u"&DEV_" + hexadecimal(number, 4);
		device.hardware = {base + u"&SUBSYS_" + subsystem + u"&REV_" + hexadecimal(revision, 2), base + u"&SUBSYS_" + subsystem, base + u"&CC_" + hexadecimal(code, 6),
			base + u"&CC_" + hexadecimal(code >> 8, 4)};
		device.compatible = {base + u"&REV_" + hexadecimal(revision, 2), base, u"PCI\\CC_" + hexadecimal(code, 6), u"PCI\\CC_" + hexadecimal(code >> 8, 4)};
		// The last part tells devices with the same identifiers apart: the place on the bus, which stays from one start to the next.
		device.instance = device.hardware[0] + u"\\" + hexadecimal(domain, 1) + u"&" + hexadecimal(bus, 2) + u"&0&" + hexadecimal(slot << 3 | function, 2);
		device.maker = maker.empty() ? u"(Standard system devices)" : from_utf8(maker);
		device.description = name.empty() ? std::u16string(kind.description) : kind.setup == u"Display" ? from_utf8(maker + " " + name) : from_utf8(name);
		device.bus = bus;
		device.address = slot << 16 | function;
		device.location = from_utf8("PCI bus " + std::to_string(bus) + ", device " + std::to_string(slot) + ", function " + std::to_string(function));
		if (kind.setup == u"Display") {
			device.driver_version = display_driver_version(vendor, first_line(sources.sys / "module/nvidia/version"));
			device.interfaces.push_back({display_interface, interface_path(device.instance, display_interface)});
		} else {
			device.driver_version = u"10.0.19041.1";
		}
		device.driver_provider = kind.setup == u"Display" ? device.maker : u"Microsoft";
		// The adapter the firmware started on is the first one of its class.
		found.emplace_back(kind.setup == u"Display" && first_line(directory / "boot_vga") == "1", std::move(device));
	}
	std::stable_sort(found.begin(), found.end(), [](const auto &left, const auto &right) { return left.first > right.first; });
	for (auto &[first, device] : found)
		tree.push_back(std::move(device));
}

void add_disks(std::vector<HostDevice> &tree, const DeviceSources &sources)
{
	uint32_t place = 0;
	for (const auto &directory : entries(sources.sys / "block")) {
		std::error_code error;
		// Disks made of files or of memory have no device below them.
		if (!fs::exists(directory / "device", error))
			continue;
		auto model = first_line(directory / "device/model");
		if (model.empty())
			model = "Disk";
		std::u16string identifier;
		for (const auto letter : from_utf8(model))
			identifier += letter == u' ' || letter == u'\\' || letter == u'#' || letter == u'/' || letter == u',' ? u'_' : letter;
		const auto name = directory.filename().string();
		HostDevice device;
		device.setup = &setup_class(u"DiskDrive");
		device.hardware = {u"SCSI\\Disk" + identifier, u"GenDisk"};
		device.compatible = {u"SCSI\\Disk", u"SCSI\\RAW"};
		device.instance = u"SCSI\\Disk&Prod_" + identifier + u"\\4&" + hexadecimal(place, 8) + u"&0&000000";
		device.description = u"Disk drive";
		device.maker = u"(Standard disk drives)";
		device.location = from_utf8("Bus Number 0, Target Id " + std::to_string(place) + ", LUN 0");
		device.address = place++;
		device.driver_version = u"10.0.19041.1";
		device.driver_provider = u"Microsoft";
		device.interfaces.push_back({disk_interface, interface_path(device.instance, disk_interface)});
		tree.push_back(std::move(device));
	}
}
