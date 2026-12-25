#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// Lossless UTF-16 <-> UTF-8; lone surrogates become U+FFFD so host paths and messages stay valid text.
std::string to_utf8(std::u16string_view text);
std::u16string from_utf8(std::string_view text);
// Windows compares names with simple case mapping, never locale rules.
char16_t fold_case(char16_t character);
char16_t upper_case(char16_t character);
bool equal_fold(std::u16string_view left, std::u16string_view right);
int compare_fold(std::u16string_view left, std::u16string_view right);
std::u16string widen_ascii(std::string_view text);
// ANSI text of the process code page (1252, 437, ...) as UTF-16; unmapped bytes become U+FFFD.
std::u16string from_ansi(std::string_view text, uint32_t code_page);
// Inverse of from_ansi; characters the code page lacks become '?'.
std::string to_ansi(std::u16string_view text, uint32_t code_page);
// The code pages CP_ACP and CP_OEMCP stand for in this process: those of the system's locale, unless the program's manifest asks for
// UTF-8 (see locales.h).
uint32_t system_ansi_page();
uint32_t system_oem_page();
void use_unicode_ansi_page();

// A Unicode normalization form of the text (UAX #15); no value when it holds a lone surrogate.
std::optional<std::u16string> normalize_unicode(std::u16string_view text, bool composed, bool compatibility);

}
