#pragma once

#include "pe.h"

namespace raven {

struct ImageMapping {
	uint64_t address;
	uint64_t size;
	uint64_t file_offset;
	int protection;
};

// Owns shared storage; guest mappings must stop using its descriptor before destruction.
class LoadedImage {
public:
	// An image mapped only to be read keeps its contents as they are wherever it lands: nothing in it runs.
	LoadedImage(const PEImage &image, uint64_t base, bool relocated = true);
	~LoadedImage();
	LoadedImage(LoadedImage &&other) noexcept;
	LoadedImage &operator=(LoadedImage &&other) noexcept;
	LoadedImage(const LoadedImage &) = delete;
	LoadedImage &operator=(const LoadedImage &) = delete;
	std::span<uint8_t> data();
	std::span<const uint8_t> data() const;
	std::vector<ImageMapping> mappings() const;
	int descriptor() const;
	uint64_t base() const;
	size_t relocation_count() const;
	// Moves an image nothing wrote to since it was made at the address `image` asks for, as if it had been made at `base`.
	void move(const PEImage &image, uint64_t base);
	// Gives the image storage of its own at the same host address, with the same contents: a process forked from a warm host writes to
	// its images, and the host's must stay as they were for the next process. An image that `lends` its pages copies only those the
	// guest may write and those of the addresses in `shared`, which this process writes for the guest to read; the others stay the
	// host's until someone writes to them, and what is written there then is seen on the writing side alone.
	void detach(bool lends = false, std::span<uint8_t *const> shared = {});
	// The pages still lent, which a guest maps privately from lender(), and the descriptor to read them from.
	const std::vector<ImageMapping> &lent() const;
	int lender() const;

private:
	int fd = -1, lending = -1;
	std::vector<ImageMapping> lent_pages;
	uint8_t *storage = nullptr;
	size_t size = 0;
	uint64_t address = 0;
	size_t relocated = 0;
	std::vector<int> protections;
	void relocate(const PEImage &image);
	void release();
};

}
