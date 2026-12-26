#pragma once

#include <cstdint>

namespace raven {

class NativeProcess;
struct DesktopBitmap;

// Memory of the program that a bitmap is a copy of, top row first.
struct DrawnMemory {
	uint64_t address;
	uint32_t pitch, row_bytes;
	void take(NativeProcess &process, DesktopBitmap &bitmap) const;
	void give(NativeProcess &process, const DesktopBitmap &bitmap) const;
};

}
