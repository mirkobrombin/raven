#include "device_tree.h"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using namespace raven;
namespace fs = std::filesystem;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static void put(const fs::path &path, std::string_view text)
{
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << text;
}

static void pci(const fs::path &directory, const char *vendor, const char *device, const char *code)
{
	put(directory / "vendor", vendor);
	put(directory / "device", device);
	put(directory / "class", code);
	put(directory / "revision", "0x04\n");
	put(directory / "subsystem_vendor", "0x17aa\n");
	put(directory / "subsystem_device", "0x50d1\n");
}

int main()
{
	const fs::path root = fs::temp_directory_path() / ("raven-device-tree-" + std::to_string(::getpid()));
	int result = 0;
	try {
		const auto sys = root / "sys";
		pci(sys / "bus/pci/devices/0000:00:02.0", "0x8086\n", "0xa7a0\n", "0x030000\n");
		pci(sys / "bus/pci/devices/0000:01:00.0", "0x10de\n", "0x2684\n", "0x030000\n");
		pci(sys / "bus/pci/devices/0000:00:1f.3", "0x8086\n", "0x51ca\n", "0x040300\n");
		put(sys / "bus/pci/devices/0000:01:00.0/boot_vga", "1\n");
		put(sys / "module/nvidia/version", "570.86\n");
		put(sys / "block/nvme0n1/device/model", "Fast Disk 1TB   \n");
		fs::create_directories(sys / "block/loop0");
		const char gamepad[] = "\x05\x01\x09\x05\xa1\x01\x09\x30\x15\x00\x25\x7f\x75\x08\x95\x01\x81\x02\xc0";
		const char keyboard[] = "\x05\x01\x09\x06\xa1\x01\x09\x30\x15\x00\x25\x7f\x75\x08\x95\x01\x81\x02\xc0";
		put(sys / "class/hidraw/hidraw0/device/report_descriptor", {keyboard, sizeof keyboard - 1});
		put(sys / "class/hidraw/hidraw3/device/report_descriptor", {gamepad, sizeof gamepad - 1});
		put(sys / "class/hidraw/hidraw3/device/uevent", "DRIVER=playstation\nHID_ID=0003:0000054C:00000CE6\nHID_NAME=Wireless Controller\nHID_UNIQ=a0:b1\n");
		put(root / "pci.ids", "# names\n10de  NVIDIA Corporation\n\t2684  AD102\n8086  Intel Corporation\n\t51ca  Audio\n\ta7a0  Raptor Lake-P\n\t\t17aa 50d1  A laptop\nC 03  Display controller\n");
		const auto tree = read_device_tree({sys, root / "dev", {root / "missing", root / "pci.ids"}});
		check(tree.size() == 6 && tree[0].instance == u"HTREE\\ROOT\\0", "the tree has other devices");
		check(tree[1].instance.starts_with(u"PCI\\VEN_10DE&DEV_2684&SUBSYS_50D117AA&REV_04\\") && tree[1].driver_version == u"32.0.15.7086", "the first adapter is not the firmware's");
		check(tree[1].driver == u"{4d36e968-e325-11ce-bfc1-08002be10318}\\0000" && tree[1].description == u"NVIDIA Corporation AD102", "the first adapter has another name");
		check(tree[2].setup->name == u"Display" && tree[2].driver.ends_with(u"\\0001") && tree[2].address == 0x20000 && tree[2].maker == u"Intel Corporation", "the second adapter is wrong");
		check(tree[3].setup->name == u"Media" && tree[3].description == u"Audio" && tree[3].location == u"PCI bus 0, device 31, function 3", "the audio device is wrong");
		check(tree[4].setup->name == u"DiskDrive" && tree[4].hardware[0] == u"SCSI\\DiskFast_Disk_1TB" && tree[4].interfaces.size() == 1, "the disk is wrong");
		const auto &pad = tree[5];
		check(pad.hardware[0] == u"HID\\VID_054C&PID_0CE6" && pad.vendor == 0x54c && pad.name == u"Wireless Controller" && pad.serial == u"a0:b1", "the controller is wrong");
		check(pad.interfaces[0].path == u"\\\\?\\HID#VID_054C&PID_0CE6#7&00000003&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}" && pad.node == root / "dev/hidraw3", "the controller has another file");
		check(find_setup_class(u"display") == tree[1].setup && find_setup_class(tree[5].setup->guid) == tree[5].setup && !find_setup_class(u"nothing"), "a class was not found");
		check(read_device_tree({root / "missing", root, {}}).size() == 1, "a host without devices has some");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		result = 1;
	}
	std::error_code error;
	fs::remove_all(root, error);
	return result;
}
