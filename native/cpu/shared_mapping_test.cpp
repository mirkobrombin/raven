#include "native_cpu.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <iostream>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

template<typename F> static void rejected(F operation)
{
	try { operation(); } catch (const std::runtime_error &) { return; }
	throw std::runtime_error("invalid shared mapping was accepted");
}

static size_t descriptors()
{
	return size_t(std::distance(std::filesystem::directory_iterator("/proc/self/fd"), std::filesystem::directory_iterator{}));
}

static void mappings(const std::string &bootstrap, raven::NativeMode mode)
{
	const auto before = descriptors();
	{
		const std::array<raven::LoadedImage *, 0> images{};
		raven::NativeProcess process(images, bootstrap, std::chrono::seconds(2), mode);
		rejected([&] { process.map_descriptor(-1, 4096); });
		const auto code = process.map_memory(4096, PROT_READ | PROT_WRITE);
		const std::vector<uint8_t> x64{0x8b, 0x01, 0x83, 0xc0, 0x01, 0x89, 0x01, 0xc3};
		const std::vector<uint8_t> x86{0x8b, 0x4c, 0x24, 0x04, 0x8b, 0x01, 0x83, 0xc0, 0x01, 0x89, 0x01, 0xc2, 0x04, 0x00};
		process.write_memory(code, mode == raven::NativeMode::x64 ? x64 : x86);
		process.protect_memory(code, 4096, PROT_READ | PROT_EXEC);
		for (uint32_t iteration = 0; iteration < 8; ++iteration) {
			const int file = memfd_create("native-shared-mapping", MFD_CLOEXEC);
			check(file >= 0 && ftruncate(file, 8192) == 0, "cannot create mapping fixture");
			auto *host = static_cast<uint32_t *>(mmap(nullptr, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0));
			check(host != MAP_FAILED, "cannot map fixture in host");
			host[0] = 777;
			host[1024] = 40 + iteration;
			rejected([&] { process.map_descriptor(file, 0); });
			rejected([&] { process.map_descriptor(file, 4095); });
			rejected([&] { process.map_descriptor(file, 4096, 1); });
			rejected([&] { process.map_descriptor(file, 4096, UINT64_MAX); });
			const auto path = "/proc/self/fd/" + std::to_string(file);
			const int readonly = open(path.c_str(), O_RDONLY | O_CLOEXEC);
			check(readonly >= 0, "cannot open readonly fixture descriptor");
			rejected([&] { process.map_descriptor(readonly, 4096); });
			close(readonly);
			const auto address = process.map_descriptor(file, 4096, 4096);
			check(address % 65536 == 0 && (mode != raven::NativeMode::x86 || address < UINT32_MAX), "mapping alignment or x86 address differs");
			close(file);
			const std::array<uint64_t, 1> arguments{address};
			const auto result = process.call(code, arguments, std::chrono::seconds(2));
			check(result.stop == raven::NativeStop::returned && result.value == 41 + iteration && host[1024] == 41 + iteration && host[0] == 777,
				"guest CPU did not share the exact nonzero-offset mapping after descriptor close");
			const std::array<uint8_t, 4> bytes{0x12, 0x34, 0x56, 0x78};
			process.write_memory(address, bytes);
			check(host[1024] == 0x78563412 && process.read_memory(address, 4) == std::vector<uint8_t>(bytes.begin(), bytes.end()),
				"host and guest mapping updates disagree");
			process.protect_memory(address, 4096, PROT_READ);
			rejected([&] { process.write_memory(address, bytes); });
			check(process.read_memory(address, 4) == std::vector<uint8_t>(bytes.begin(), bytes.end()), "readonly shared view lost readable bytes");
			process.protect_memory(address, 4096, PROT_NONE);
			rejected([&] { process.read_memory(address, 4); });
			process.protect_memory(address, 4096, PROT_READ | PROT_WRITE);
			rejected([&] { process.read_memory(address + 4096, 1); });
			process.unmap_memory(address);
			rejected([&] { process.read_memory(address, 4); });
			munmap(host, 8192);
		}
		// Memory of the process's own that the host maps too: each view is zero at first and after what lay before it is gone, and apart
		// from the others.
		const auto beside = process.map_shared_memory(4096, PROT_READ | PROT_WRITE);
		const std::array<uint8_t, 4> kept{9, 8, 7, 6}, zero{};
		process.write_memory(beside, kept);
		for (uint32_t iteration = 0; iteration < 8; ++iteration) {
			const auto address = iteration % 2 ? process.map_memory(8192, PROT_NONE) : process.map_shared_memory(8192, PROT_READ | PROT_WRITE);
			if (iteration % 2) {
				process.share_memory(address, 8192);
				rejected([&] { process.share_memory(address, 8192); });
				process.protect_memory(address, 8192, PROT_READ | PROT_WRITE);
			}
			const std::array<uint64_t, 1> arguments{address + 4096};
			for (uint64_t call = 1; call < 3; ++call)
				check(process.call(code, arguments, std::chrono::seconds(2)).value == call, "a new view does not begin as zero or loses a write");
			process.discard_memory(address, 8192);
			check(process.read_memory(address + 4096, 4) == std::vector<uint8_t>(zero.begin(), zero.end()), "a discarded view kept its bytes");
			process.write_memory(address, kept);
			process.unmap_memory(address);
			rejected([&] { process.read_memory(address, 4); });
		}
		check(process.read_memory(beside, 4) == std::vector<uint8_t>(kept.begin(), kept.end()), "another view's end changed this one");
		// A block given back is the next one of its size, zero again; one the guest protected is released instead.
		process.return_shared_memory(beside);
		const auto larger = process.map_shared_memory(8192, PROT_READ | PROT_WRITE), again = process.map_shared_memory(4096, PROT_READ | PROT_WRITE);
		check(larger != beside && again == beside && process.read_memory(again, 4096) == std::vector<uint8_t>(4096), "a block given back is not reused as zero");
		process.unmap_memory(larger);
		process.protect_memory(again, 4096, PROT_READ);
		process.return_shared_memory(again);
		rejected([&] { process.read_memory(again, 1); });
		// Pages the host maps for itself, in views that start on the allocation granularity and do not touch.
		const auto pages = process.store_pages(8192);
		auto *const own = static_cast<uint32_t *>(mmap(nullptr, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, pages.descriptor, off_t(pages.offset)));
		check(own != MAP_FAILED, "cannot map stored pages");
		const auto first = process.map_stored(pages.offset, 8192), second = process.map_stored(pages.offset + 4096, 4096);
		check(first % 65536 == 0 && second % 65536 == 0 && first != second && (mode != raven::NativeMode::x86 || second < UINT32_MAX), "a stored view's place differs");
		own[1024] = 0x01020304;
		check(process.read_memory(second, 4) == process.read_memory(first + 4096, 4) && process.read_memory(second, 1)[0] == 4, "stored pages differ between views");
		process.unmap_memory(first);
		process.unmap_memory(second);
		munmap(own, 8192);
		process.unmap_memory(code);
	}
	check(descriptors() == before, "native descriptor channel leaked a host file");
}

int main(int argc, char **argv)
{
	try {
		if (argc != 2)
			throw std::runtime_error("bootstrap path required");
		mappings(argv[1], raven::NativeMode::x64);
		mappings(argv[1], raven::NativeMode::x86);
		std::cout << "Native x64/x86 descriptor transfer, CPU shared writes, offsets, lifetime, rejection and cleanup passed\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}
