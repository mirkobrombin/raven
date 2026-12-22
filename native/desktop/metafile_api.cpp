#include "api.h"
#include "gdi.h"
#include "metafile.h"
#include "nt/api.h"

#include <algorithm>
#include <cstring>

// Metafiles as objects: the contexts that record them, the bytes they are made of and what their headers tell. The guest plays them and
// reads and writes their files (see raven-user32's metafile.c).

namespace raven {

namespace {

uint32_t field(const std::vector<uint8_t> &bytes, size_t at, size_t width = 4)
{
	uint32_t value = 0;
	if (at + width <= bytes.size())
		std::memcpy(&value, bytes.data() + at, width);
	return value;
}

bool enhanced_file(const std::vector<uint8_t> &bytes)
{
	return bytes.size() >= 88 && field(bytes, 0) == emr_header && field(bytes, 40) == 0x464d4520 && field(bytes, 4) >= 88 &&
		field(bytes, 4) <= bytes.size() && field(bytes, 48) <= bytes.size();
}

bool windows_file(const std::vector<uint8_t> &bytes)
{
	const auto kind = field(bytes, 0, 2), version = field(bytes, 4, 2);
	return bytes.size() >= 18 && (kind == 1 || kind == 2) && field(bytes, 2, 2) == 9 && (version == 0x300 || version == 0x100);
}

}
