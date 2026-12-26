// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Functions the older library had for each kind of character, and which newer ones leave to the program.

#include <istream>

namespace std {

OLDER_EXPORT basic_istream<char> &__cdecl ws(basic_istream<char> &stream)
{
	return ws<char, char_traits<char>>(stream);
}

OLDER_EXPORT basic_istream<wchar_t> &__cdecl ws(basic_istream<wchar_t> &stream)
{
	return ws<wchar_t, char_traits<wchar_t>>(stream);
}

OLDER_EXPORT basic_istream<unsigned short> &__cdecl ws(basic_istream<unsigned short> &stream)
{
	return ws<unsigned short, char_traits<unsigned short>>(stream);
}

}
