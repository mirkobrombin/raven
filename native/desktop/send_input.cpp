#include "windows.h"
#include "us_layout.h"
#include "nt/raven_input.h"

#include <algorithm>
#include <cstring>

namespace raven {

namespace {

// KEYBDINPUT and MOUSEINPUT flags.
constexpr uint32_t key_extended = 0x1, key_up = 0x2, key_unicode = 0x4, key_scancode = 0x8;
constexpr uint32_t mouse_move = 0x1, mouse_wheel = 0x800, mouse_hwheel = 0x1000, mouse_absolute = 0x8000;

// The virtual key of an extended scan code: the keys of the cursor block and the Windows keys.
uint32_t extended_key(uint32_t scan)
{
	switch (scan) {
	case 0x1c: return 0x0d;
	case 0x1d: return 0xa3;
	case 0x35: return 0x6f;
	case 0x38: return 0xa5;
	case 0x47: return 0x24;
	case 0x48: return 0x26;
	case 0x49: return 0x21;
	case 0x4b: return 0x25;
	case 0x4d: return 0x27;
	case 0x4f: return 0x23;
	case 0x50: return 0x28;
	case 0x51: return 0x22;
	case 0x52: return 0x2d;
	case 0x53: return 0x2e;
	case 0x5b: return 0x5b;
	case 0x5c: return 0x5c;
	case 0x5d: return 0x5d;
	default: return 0;
	}
}

// The scan code of a virtual key, as MapVirtualKey gives it, and whether the key is an extended one whatever the caller says.
std::pair<uint32_t, bool> scan_of(uint32_t vk)
{
	switch (vk) {
	case 0xa0: return {0x2a, false};
	case 0xa1: return {0x36, false};
	case 0xa2: return {0x1d, false};
	case 0xa3: return {0x1d, true};
	case 0xa4: return {0x38, false};
	case 0xa5: return {0x38, true};
	case 0x5b: case 0x5c: case 0x5d: return {vk, true};
	default: break;
	}
	for (uint32_t scan = 1; scan < 89; ++scan)
		if (scan_to_vk[scan] == vk)
			return {scan, false};
	return {0, false};
}

}

