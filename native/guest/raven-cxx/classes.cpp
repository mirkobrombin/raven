// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What the C++ library of Visual C++ 2012 and 2013 exported and later ones keep in their headers or call by another name: placeholders, tags of
// locks, bases of the containers, names of errors.

#include <exception>

namespace std {

template <int number>
class _Ph {};

namespace placeholders {

OLDER_EXPORT _Ph<1> _1;
OLDER_EXPORT _Ph<2> _2;
OLDER_EXPORT _Ph<3> _3;
OLDER_EXPORT _Ph<4> _4;
OLDER_EXPORT _Ph<5> _5;
OLDER_EXPORT _Ph<6> _6;
OLDER_EXPORT _Ph<7> _7;
OLDER_EXPORT _Ph<8> _8;
OLDER_EXPORT _Ph<9> _9;
OLDER_EXPORT _Ph<10> _10;
OLDER_EXPORT _Ph<11> _11;
OLDER_EXPORT _Ph<12> _12;
OLDER_EXPORT _Ph<13> _13;
OLDER_EXPORT _Ph<14> _14;
OLDER_EXPORT _Ph<15> _15;
OLDER_EXPORT _Ph<16> _16;
OLDER_EXPORT _Ph<17> _17;
OLDER_EXPORT _Ph<18> _18;
OLDER_EXPORT _Ph<19> _19;
OLDER_EXPORT _Ph<20> _20;

}

struct adopt_lock_t {};
struct defer_lock_t {};
struct try_to_lock_t {};

extern OLDER_EXPORT const adopt_lock_t adopt_lock{};
extern OLDER_EXPORT const defer_lock_t defer_lock{};
extern OLDER_EXPORT const try_to_lock_t try_to_lock{};

struct OLDER_EXPORT _Container_base0 {
	void _Swap_all(_Container_base0 &other);
};

void _Container_base0::_Swap_all(_Container_base0 &) {}

struct _Container_base12;
struct _Iterator_base12;

struct _Container_proxy {
	const _Container_base12 *_Mycont;
	_Iterator_base12 *_Myfirstiter;
};

struct _Iterator_base12 {
	_Container_proxy *_Myproxy;
	_Iterator_base12 *_Mynextiter;
};

// The base of containers that know their iterators, which programs built for debugging have.
struct OLDER_EXPORT _Container_base12 {
	_Container_base12();
	_Container_base12(const _Container_base12 &);
	_Container_base12 &operator=(const _Container_base12 &);
	~_Container_base12();
	_Iterator_base12 **_Getpfirst() const;
	void _Orphan_all();
	void _Swap_all(_Container_base12 &other);

	_Container_proxy *_Myproxy;
};

_Container_base12::_Container_base12() : _Myproxy(nullptr) {}

_Container_base12::_Container_base12(const _Container_base12 &) : _Myproxy(nullptr) {}

_Container_base12 &_Container_base12::operator=(const _Container_base12 &)
{
	return *this;
}

_Container_base12::~_Container_base12()
{
	_Orphan_all();
}

_Iterator_base12 **_Container_base12::_Getpfirst() const
{
	return _Myproxy ? &_Myproxy->_Myfirstiter : nullptr;
}
