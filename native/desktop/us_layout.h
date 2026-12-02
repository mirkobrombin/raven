#pragma once

// The one keyboard layout the user32 key functions translate with, US English, shared by MapVirtualKey, ToUnicode and SendInput.

#include <cstdint>
#include <utility>

namespace raven {

// US keyboard layout: virtual key by set-1 scan code (non-extended keys).
inline constexpr uint8_t scan_to_vk[89] = {
	0, 0x1b, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xbd, 0xbb, 0x08, 0x09,
	'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xdb, 0xdd, 0x0d, 0x11, 'A', 'S',
	'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xba, 0xde, 0xc0, 0x10, 0xdc, 'Z', 'X', 'C', 'V',
	'B', 'N', 'M', 0xbc, 0xbe, 0xbf, 0x10, 0x6a, 0x12, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
	0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x24, 0x26, 0x21, 0x6d, 0x25, 0x0c, 0x27, 0x6b, 0x23,
	0x28, 0x22, 0x2d, 0x2e, 0, 0, 0, 0x7a, 0x7b,
};

// Character a virtual key produces on the US layout; the second value applies with Shift.
inline std::pair<char16_t, char16_t> key_characters(uint32_t vk)
{
	if (vk >= 'A' && vk <= 'Z')
		return {char16_t(vk + 32), char16_t(vk)};
	if (vk >= '0' && vk <= '9') {
		static const char16_t shifted[] = u")!@#$%^&*(";
		return {char16_t(vk), shifted[vk - '0']};
	}
	switch (vk) {
	case 0x20: return {' ', ' '};
	case 0x0d: return {'\r', '\r'};
	case 0x09: return {'\t', '\t'};
	case 0x08: return {'\b', '\b'};
	case 0x1b: return {0x1b, 0x1b};
	case 0xba: return {';', ':'};
	case 0xbb: return {'=', '+'};
	case 0xbc: return {',', '<'};
	case 0xbd: return {'-', '_'};
	case 0xbe: return {'.', '>'};
	case 0xbf: return {'/', '?'};
	case 0xc0: return {'`', '~'};
	case 0xdb: return {'[', '{'};
	case 0xdc: return {'\\', '|'};
	case 0xdd: return {']', '}'};
	case 0xde: return {'\'', '"'};
	case 0x6a: return {'*', '*'};
	case 0x6b: return {'+', '+'};
	case 0x6d: return {'-', '-'};
	case 0x6e: return {'.', '.'};
	case 0x6f: return {'/', '/'};
	default:
		if (vk >= 0x60 && vk <= 0x69)
			return {char16_t('0' + vk - 0x60), char16_t('0' + vk - 0x60)};
		return {0, 0};
	}
}

}
