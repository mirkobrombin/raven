#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// The devices of the host as Windows names them: a tree under a root, each with the identifiers, the setup class and the interfaces the
// configuration manager tells of. The same devices are there for every call that lists hardware.

namespace raven {

using Guid = std::array<uint8_t, 16>;

// "{4d36e968-e325-11ce-bfc1-08002be10318}", with capital letters where a caller compares it as text.
std::u16string guid_text(const Guid &guid, bool capitals = false);

struct SetupClass {
	std::u16string name;
	Guid guid;
	// What people read.
	std::u16string label;
};
// The classes Windows installs of its own accord.
const std::vector<SetupClass> &setup_classes();
// The class of that name; the names are the ones Windows installs.
const SetupClass &setup_class(std::u16string_view name);
// The class a program calls its device's, compared without regard to case; null for one that is not known.
const SetupClass *find_setup_class(std::u16string_view name);
const SetupClass *find_setup_class(const Guid &guid);

inline constexpr Guid hid_interface{0xb2, 0x55, 0x1e, 0x4d, 0x6f, 0xf1, 0xcf, 0x11, 0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30};
inline constexpr Guid display_interface{0xca, 0x05, 0x04, 0x5b, 0xa2, 0x51, 0xe2, 0x4c, 0xa3, 0x82, 0xf1, 0xcd, 0x07, 0x86, 0x1d, 0x9c};
inline constexpr Guid disk_interface{0x07, 0x63, 0xf5, 0x53, 0xbf, 0xb6, 0xd0, 0x11, 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b};

struct DeviceInterface {
	Guid guid;
	// The name programs open, "\\?\HID#VID_054C&PID_0CE6#...#{4d1e55b2-...}".
	std::u16string path;
};

struct HostDevice {
	// "PCI\VEN_8086&DEV_A7A0&SUBSYS_50D117AA&REV_04\3&11583659&0&10".
	std::u16string instance;
	const SetupClass *setup = nullptr;
	std::u16string description, maker, location;
	// "{4d36e968-...}\0000", the key of the device's driver under Control\Class, and what the driver says of itself.
	std::u16string driver, driver_version, driver_provider;
	std::vector<std::u16string> hardware, compatible;
	uint32_t bus = 0, address = 0;
	std::vector<DeviceInterface> interfaces;
	// The device file behind it on the host, for the ones programs talk to.
	std::filesystem::path node;
	// What a controller calls itself.
	std::u16string name, serial;
	uint16_t vendor = 0, product = 0;
};

struct DeviceSources {
	std::filesystem::path sys = "/sys", dev = "/dev";
	// The lists of names of PCI devices; the first there is, is used.
	std::vector<std::filesystem::path> names{"/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids"};
};

// The root first, then its devices: PCI ones, disks, and the controllers that speak the HID protocol. Keyboards, mice and the like are left
// out, as what is typed into other programs is not for a program to read.
std::vector<HostDevice> read_device_tree(const DeviceSources &sources = {});

// The version Windows would give a driver: NVIDIA's own number, and for others one recent enough for the programs that compare it.
std::u16string display_driver_version(uint16_t vendor, const std::string &kernel_version);

}
