/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Every template of the library for one kind of character, which LETTER names. */
#include "operators.h"

namespace std {


#define KIND char_traits<LETTER>
#define MEMORY allocator<LETTER>
#define TEXT basic_string<LETTER>
#define OUTPUT basic_ostream<LETTER>
#define INPUT basic_istream<LETTER>

/* A program that takes all this from the library asks for it with IMPORTED. */
#ifdef IMPORTED
#define MAKE extern
#else
#define MAKE
locale::id ctype<LETTER>::id;
#ifdef WIDE
locale::id codecvt<LETTER, char, mbstate_t>::id;
#else
const size_t ctype<LETTER>::table_size = 256;
template <class E, class B, class C>
locale::id codecvt<E, B, C>::id;
#endif
#define PART(name) \
	template <class E> \
	locale::id name<E>::id;
#define PART_WITH(name) \
	template <class E, class I> \
	locale::id name<E, I>::id;
PART(collate)
PART(messages)
PART(numpunct)
PART_WITH(num_get)
PART_WITH(num_put)
PART_WITH(money_get)
PART_WITH(money_put)
PART_WITH(time_get)
PART_WITH(time_put)
template <class E, bool INTL>
locale::id moneypunct<E, INTL>::id;
#undef PART
#undef PART_WITH
#endif

#ifndef WIDE
MAKE template class EXPORT codecvt<LETTER, char, mbstate_t>;
#endif
#define PART(name) MAKE template class EXPORT name<LETTER>;
PART(collate)
PART(messages)
PART(numpunct)
PART(num_get)
PART(num_put)
PART(money_get)
PART(money_put)
PART(time_get)
PART(time_put)
MAKE template class EXPORT _Mpunct<LETTER>;
MAKE template class EXPORT moneypunct<LETTER, false>;
MAKE template class EXPORT moneypunct<LETTER, true>;

MAKE template class EXPORT basic_string<LETTER>;
MAKE template class EXPORT basic_streambuf<LETTER>;
MAKE template class EXPORT basic_ios<LETTER>;
MAKE template class EXPORT basic_ostream<LETTER>;
MAKE template class EXPORT basic_istream<LETTER>;
MAKE template class EXPORT basic_iostream<LETTER>;
MAKE template class EXPORT basic_filebuf<LETTER>;
MAKE template class EXPORT basic_ifstream<LETTER>;
MAKE template class EXPORT basic_ofstream<LETTER>;
MAKE template class EXPORT basic_fstream<LETTER>;
MAKE template class EXPORT basic_stringbuf<LETTER>;
MAKE template class EXPORT basic_istringstream<LETTER>;
MAKE template class EXPORT basic_ostringstream<LETTER>;
MAKE template class EXPORT basic_stringstream<LETTER>;

#define COMPARES(sign) \
	MAKE template EXPORT bool __cdecl operator sign<LETTER, KIND, MEMORY>(const TEXT &, const TEXT &); \
	MAKE template EXPORT bool __cdecl operator sign<LETTER, KIND, MEMORY>(const LETTER *, const TEXT &); \
	MAKE template EXPORT bool __cdecl operator sign<LETTER, KIND, MEMORY>(const TEXT &, const LETTER *);
COMPARES(==)
COMPARES(!=)
COMPARES(<)
COMPARES(>)
COMPARES(<=)
COMPARES(>=)
#undef COMPARES
MAKE template EXPORT TEXT __cdecl operator+<LETTER, KIND, MEMORY>(const TEXT &, const TEXT &);
MAKE template EXPORT TEXT __cdecl operator+<LETTER, KIND, MEMORY>(const LETTER *, const TEXT &);
MAKE template EXPORT TEXT __cdecl operator+<LETTER, KIND, MEMORY>(LETTER, const TEXT &);
MAKE template EXPORT TEXT __cdecl operator+<LETTER, KIND, MEMORY>(const TEXT &, const LETTER *);
MAKE template EXPORT TEXT __cdecl operator+<LETTER, KIND, MEMORY>(const TEXT &, LETTER);

MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, LETTER);
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, const LETTER *);
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND, MEMORY>(OUTPUT &, const TEXT &);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, LETTER &);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, LETTER *);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND, MEMORY>(INPUT &, TEXT &);
MAKE template EXPORT INPUT &__cdecl getline<LETTER, KIND, MEMORY>(INPUT &, TEXT &, LETTER);
MAKE template EXPORT INPUT &__cdecl getline<LETTER, KIND, MEMORY>(INPUT &, TEXT &);
#ifdef WIDE
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, const short *);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, short *);
#else
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, signed char);
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, unsigned char);
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, const signed char *);
MAKE template EXPORT OUTPUT &__cdecl operator<<<LETTER, KIND>(OUTPUT &, const unsigned char *);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, signed char &);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, unsigned char &);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, signed char *);
MAKE template EXPORT INPUT &__cdecl operator>><LETTER, KIND>(INPUT &, unsigned char *);
#endif

#undef KIND
#undef MEMORY
#undef TEXT
#undef OUTPUT
#undef INPUT
#undef PART
#undef MAKE

}
