#include "loaded_image.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <system_error>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace raven {

static constexpr size_t page_size = 4096;

LoadedImage::LoadedImage(const PEImage &image, uint64_t base, bool relocated)
	: size(image.image_size), address(base)
{
	const uint64_t limit = image.is_64 ? 0x800000000000ULL : 0x100000000ULL;
	if (!(image.characteristics & 2))
		throw std::runtime_error("PE is not an executable image");
	if (!base || base % 65536 || base >= limit || size > limit - base)
		throw std::runtime_error("invalid guest image base");
	if (sysconf(_SC_PAGESIZE) != static_cast<long>(page_size))
		throw std::runtime_error("shared PE images require 4096-byte host pages");
	if (size > 1024ULL * 1024 * 1024)
		throw std::runtime_error("PE image exceeds initial mapping size limit");
	protections.resize((size + page_size - 1) / page_size, PROT_NONE);
	fd = memfd_create("raven-image", MFD_CLOEXEC);
	if (fd < 0)
		throw std::system_error(errno, std::generic_category(), "create PE backing file");
	try {
		if (ftruncate(fd, static_cast<off_t>(size)) != 0)
			throw std::system_error(errno, std::generic_category(), "size PE backing file");
		// The contents go in through the descriptor: copying them through the mapping took a page fault for every page of a library
		// of hundreds of megabytes, in every process that loads it.
		const auto put = [&](std::span<const uint8_t> source, uint64_t offset) {
			for (size_t done = 0; done < source.size();) {
				const auto written = pwrite(fd, source.data() + done, source.size() - done, static_cast<off_t>(offset + done));
				if (written < 0 && errno == EINTR)
					continue;
				if (written <= 0)
					throw std::system_error(errno, std::generic_category(), "fill PE backing file");
				done += size_t(written);
			}
		};
		put(image.file_span(0, image.headers_size), 0);
		for (const auto &section : image.sections)
			if (section.file_size)
				put(image.file_span(section.address, section.file_size), section.address);
		void *mapping = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (mapping == MAP_FAILED)
			throw std::system_error(errno, std::generic_category(), "map PE backing file");
		storage = static_cast<uint8_t *>(mapping);
		for (size_t page = 0; page * page_size < image.headers_size; ++page)
			protections[page] = PROT_READ;
		for (const auto &section : image.sections) {
			int protection = PROT_NONE;
			if (section.characteristics & 0x40000000)
				protection |= PROT_READ;
			if (section.characteristics & 0x80000000)
				protection |= PROT_WRITE;
			if (section.characteristics & 0x20000000)
				protection |= PROT_EXEC;
			const uint64_t end = uint64_t(section.address) + std::max(section.virtual_size, section.file_size);
			for (size_t page = section.address / page_size; page * page_size < end; ++page)
				protections.at(page) |= protection;
		}
		if (base != image.image_base && relocated)
			relocate(image);
	} catch (...) {
		release();
		throw;
	}
}

void LoadedImage::move(const PEImage &image, uint64_t base)
{
	const uint64_t limit = image.is_64 ? 0x800000000000ULL : 0x100000000ULL;
	if (address != image.image_base || !base || base % 65536 || base >= limit || size > limit - base)
		throw std::runtime_error("invalid guest image base");
	address = base;
	if (base != image.image_base)
		relocate(image);
}

void LoadedImage::relocate(const PEImage &image)
{
	const auto directory = image.directories[5];
	if ((image.characteristics & 1) || !directory.address || !directory.size) {
		// An image that does not say its relocations were stripped and carries none has no address to fix, as on Windows; nor has a
		// library of resources alone, with no code to run, no imports and no thread data.
		if (!(image.characteristics & 1))
			return;
		if (!image.entry && !image.directories[1].address && !image.directories[9].address && !image.directories[13].address)
			return;
		throw std::runtime_error("PE image has no relocation table for the requested base");
	}
	const auto table = image.file_span(directory.address, directory.size);
	const size_t width = image.is_64 ? 8 : 4;
	const auto inside = [&](const auto &section, uint64_t location) {
		return location >= section.address && location < uint64_t(section.address) + std::max(section.virtual_size, section.file_size);
	};
	const auto mapped = [&](uint64_t location) {
		return location < image.headers_size || std::any_of(image.sections.begin(), image.sections.end(), [&](const auto &section) {
			return inside(section, location);
		});
	};
	// Every fixup is checked before any is applied. A block covers one page: when the page and the bytes a fixup at its end can reach lie
	// in one section, every fixup of the block is mapped, and only blocks at a section boundary are checked a byte at a time. A library
	// of hundreds of megabytes carries millions of fixups, relocated again in every process that loads it.
	// The high bit marks a 32-bit fixup in a 64-bit image.
	constexpr uint32_t narrow_fixup = 0x80000000U;
	std::vector<uint32_t> fixups;
	for (size_t offset = 0; offset < table.size();) {
		if (table.size() - offset < 8 || offset % 4)
			throw std::runtime_error("truncated or misaligned PE relocation block");
		uint32_t page = 0;
		uint32_t block_size = 0;
		for (size_t i = 0; i < 4; ++i) {
			page |= uint32_t(table[offset + i]) << (i * 8);
			block_size |= uint32_t(table[offset + 4 + i]) << (i * 8);
		}
		if (page % page_size || block_size < 8 || block_size % 2 || block_size > table.size() - offset)
			throw std::runtime_error("invalid PE relocation block");
		const uint64_t reach = uint64_t(page) + page_size - 1 + width - 1;
		const bool whole = reach < image.headers_size || std::any_of(image.sections.begin(), image.sections.end(), [&](const auto &section) {
			return inside(section, page) && inside(section, reach);
		});
		for (size_t item = offset + 8; item < offset + block_size; item += 2) {
			const uint16_t entry = uint16_t(table[item]) | uint16_t(uint16_t(table[item + 1]) << 8);
			const uint16_t type = entry >> 12;
			if (!type)
				continue;
			// A 64-bit image may also hold 32-bit fixups, as one of managed code alone widened from PE32 does for its entry stub; the
			// fixup adds the low half of the delta, as on Windows.
			if (type != (image.is_64 ? 10 : 3) && !(image.is_64 && type == 3))
				throw std::runtime_error("unsupported PE relocation type");
			const size_t reach_width = type == 3 ? 4 : 8;
			const uint64_t target = uint64_t(page) + (entry & 0xfff);
			if (target > size || reach_width > size - target || target >= narrow_fixup)
				throw std::runtime_error("PE relocation target exceeds image");
			for (size_t byte = 0; !whole && byte < reach_width; ++byte)
				if (!mapped(target + byte))
					throw std::runtime_error("PE relocation target is not mapped");
			fixups.push_back(static_cast<uint32_t>(target) | (width == 8 && type == 3 ? narrow_fixup : 0));
		}
		offset += block_size;
	}
	const uint64_t delta = address - image.image_base;
	for (auto fixup : fixups) {
		const bool narrow = fixup & narrow_fixup;
		fixup &= ~narrow_fixup;
		if (width == 8 && !narrow) {
			uint64_t value;
			std::memcpy(&value, storage + fixup, 8);
			value += delta;
			std::memcpy(storage + fixup, &value, 8);
		} else {
			uint32_t value;
			std::memcpy(&value, storage + fixup, 4);
			value += uint32_t(delta);
			std::memcpy(storage + fixup, &value, 4);
		}
	}
	relocated = fixups.size();
}

LoadedImage::~LoadedImage()
{
	release();
}

LoadedImage::LoadedImage(LoadedImage &&other) noexcept
	: fd(other.fd), lending(std::exchange(other.lending, -1)), lent_pages(std::move(other.lent_pages)), storage(other.storage),
	size(other.size), address(other.address),
	relocated(other.relocated), protections(std::move(other.protections))
{
	other.fd = -1;
	other.storage = nullptr;
	other.size = 0;
	other.address = 0;
	other.relocated = 0;
}

LoadedImage &LoadedImage::operator=(LoadedImage &&other) noexcept
{
	if (this != &other) {
		release();
		fd = other.fd;
		lending = std::exchange(other.lending, -1);
		lent_pages = std::move(other.lent_pages);
		storage = other.storage;
		size = other.size;
		address = other.address;
		relocated = other.relocated;
		protections = std::move(other.protections);
		other.fd = -1;
		other.storage = nullptr;
		other.size = 0;
		other.address = 0;
		other.relocated = 0;
	}
	return *this;
}

void LoadedImage::release()
{
	if (storage)
		munmap(storage, size);
	for (const int descriptor : {fd, lending})
		if (descriptor >= 0)
			close(descriptor);
	storage = nullptr;
	fd = lending = -1;
}

std::span<uint8_t> LoadedImage::data()
{
	return {storage, size};
}

std::span<const uint8_t> LoadedImage::data() const
{
	return {storage, size};
}

std::vector<ImageMapping> LoadedImage::mappings() const
{
	std::vector<ImageMapping> result;
	for (size_t page = 0; page < protections.size(); ++page) {
		const uint64_t offset = page * page_size;
		const uint64_t length = std::min<uint64_t>(page_size, size - offset);
		if (!result.empty() && result.back().protection == protections[page])
			result.back().size += length;
		else
			result.push_back({address + offset, length, offset, protections[page]});
	}
	return result;
}

const std::vector<ImageMapping> &LoadedImage::lent() const { return lent_pages; }
int LoadedImage::lender() const { return lending; }

void LoadedImage::detach(bool lends, std::span<uint8_t *const> shared)
{
	if (fd < 0)
		return;
	if (lends) {
		std::vector<bool> kept(protections.size());
		for (size_t page = 0; page < kept.size(); ++page)
			kept[page] = (protections[page] & PROT_WRITE) != 0;
		for (const auto *place : shared)
			if (place >= storage && place < storage + size)
				kept[size_t(place - storage) / page_size] = true;
		for (size_t page = 0; page < kept.size(); ++page)
			if (!kept[page] && !lent_pages.empty() && lent_pages.back().file_offset + lent_pages.back().size == page * page_size)
				lent_pages.back().size += page_size;
			else if (!kept[page])
				lent_pages.push_back({address + page * page_size, page_size, page * page_size, 0});
		// The guest gets a descriptor it cannot write through.
		lending = open(("/proc/self/fd/" + std::to_string(fd)).c_str(), O_RDONLY | O_CLOEXEC);
		if (lending < 0)
			lent_pages.clear();
	}
	auto pages = lent_pages.begin();
	const int copy = memfd_create("raven-image", MFD_CLOEXEC);
	if (copy < 0)
		throw std::system_error(errno, std::generic_category(), "create PE backing file");
	try {
		if (ftruncate(copy, static_cast<off_t>(size)) != 0)
			throw std::system_error(errno, std::generic_category(), "size PE backing file");
		// Only what was written is copied: the rest of an image is holes that read as zeros, which a copy of every byte would fill.
		for (off_t at = 0; at < off_t(size);) {
			const off_t data = lseek(fd, at, SEEK_DATA);
			if (data < 0)
				break;
			while (pages != lent_pages.end() && off_t(pages->file_offset + pages->size) <= data)
				++pages;
			if (pages != lent_pages.end() && off_t(pages->file_offset) <= data) {
				at = off_t(pages->file_offset + pages->size);
				continue;
			}
			const off_t end = pages != lent_pages.end() ? std::min(off_t(pages->file_offset), off_t(size)) : off_t(size);
			const off_t hole = std::min<off_t>(lseek(fd, data, SEEK_HOLE), end);
			// The kernel copies file to file without the pages being faulted into this process; a kernel that cannot copies through it.
			for (off_t done = data; done < hole;) {
				loff_t from = done, to = done;
				auto written = copy_file_range(fd, &from, copy, &to, size_t(hole - done), 0);
				if (written <= 0 && errno != EINTR)
					written = pwrite(copy, storage + done, size_t(hole - done), done);
				if (written < 0 && errno == EINTR)
					continue;
				if (written <= 0)
					throw std::system_error(errno, std::generic_category(), "fill PE backing file");
				done += written;
			}
			at = hole;
		}
		if (mmap(storage, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, copy, 0) == MAP_FAILED)
			throw std::system_error(errno, std::generic_category(), "map PE backing file");
		for (const auto &range : lent_pages)
			if (mmap(storage + range.file_offset, range.size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, lending,
				off_t(range.file_offset)) == MAP_FAILED)
				throw std::system_error(errno, std::generic_category(), "map lent PE pages");
	} catch (...) {
		close(copy);
		throw;
	}
	close(fd);
	fd = copy;
}

int LoadedImage::descriptor() const { return fd; }
uint64_t LoadedImage::base() const { return address; }
size_t LoadedImage::relocation_count() const { return relocated; }

}
