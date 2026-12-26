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

void _Container_base12::_Orphan_all()
{
	if (!_Myproxy)
		return;
	for (auto **first = &_Myproxy->_Myfirstiter; *first; *first = (*first)->_Mynextiter)
		(*first)->_Myproxy = nullptr;
}

void _Container_base12::_Swap_all(_Container_base12 &other)
{
	const auto kept = _Myproxy;
	_Myproxy = other._Myproxy;
	other._Myproxy = kept;
	if (_Myproxy)
		_Myproxy->_Mycont = this;
	if (other._Myproxy)
		other._Myproxy->_Mycont = &other;
}

// The library's own tables, which scripts/provision-cxx.py renamed: these two names return something else here.
__declspec(dllimport) const char *__cdecl _Syserror_text(int error);
__declspec(dllimport) int __cdecl _Winerror_code(int error);

OLDER_EXPORT const char *__cdecl _Syserror_map(int error)
{
	const char *const unknown = _Syserror_text(-1), *const text = error ? _Syserror_text(error) : unknown;
	return text == unknown ? nullptr : text;
}

// The texts of the sockets' errors, which were the names of the conditions themselves.
struct SocketTexts {
	static constexpr int first = 10000, count = 70, room = 32;
	char texts[count][room] = {};

	SocketTexts()
	{
		for (int index = 0; index < count; ++index) {
			const int code = _Winerror_code(first + index);
			const char *const text = code ? _Syserror_map(code) : nullptr;
			for (int at = 0; text && text[at] && at + 1 < room; ++at)
				texts[index][at] = text[at] == ' ' ? '_' : text[at];
		}
	}
};

OLDER_EXPORT const char *__cdecl _Winerror_map(int error)
{
	if (error >= SocketTexts::first && error < SocketTexts::first + SocketTexts::count) {
		static const SocketTexts sockets;
		const char *const text = sockets.texts[error - SocketTexts::first];
		return *text ? text : nullptr;
	}
	switch (error) {
	// Errors of Windows that got a condition only in later versions.
	case 50: case 53: case 67: case 87: case 109: case 121: case 206: case 258: case 1460: case 4393:
		return nullptr;
	case 123:
		return _Syserror_map(22);
	}
	const int code = _Winerror_code(error);
	return code ? _Syserror_map(code) : nullptr;
}

OLDER_EXPORT const char *__cdecl _Future_error_map(int error)
{
	static const char *const texts[] = {"broken promise", "future already retrieved", "promise already satisfied", "no state"};
	// The numbers began at 0 before 2013.
	constexpr int first = RAVEN_CXX_VERSION <= 110 ? 0 : 1;
	return error >= first && error < first + 4 ? texts[error - first] : nullptr;
}

}

namespace stdext { namespace threads {

class lock_error : public std::exception {
public:
	lock_error() : exception("lock error") {}
};

class thread_resource_error : public std::exception {
public:
	thread_resource_error() : exception("thread resource error") {}
};

OLDER_EXPORT void __cdecl _Throw_lock_error()
{
	throw lock_error();
}

OLDER_EXPORT void __cdecl _Throw_resource_error()
{
	throw thread_resource_error();
}

} }

// The characters of a number, which members of num_get that a program holds itself read under the name of the member they are in; the
// lists of exported names say which.
extern "C" const char raven_number_letters[] = "0123456789-+Ee";

// The library's own headers already have an inline _Container_base0::_Orphan_all, so the exported one has another name; it has nothing to do.
extern "C" void raven_orphan_none() {}

#ifdef _M_IX86
#pragma comment(linker, "/alternatename:?_Orphan_all@_Container_base0@std@@QAEXXZ=_raven_orphan_none")
#pragma comment(linker, "/alternatename:?_Src@?3??_Getffld@?$num_get@DV?$istreambuf_iterator@DU?$char_traits@D@std@@@std@@@std@@ABAHPADAAV?$istreambuf_iterator@DU?$char_traits@D@std@@@3@1AAVios_base@3@PAH@Z@4QBDB=_raven_number_letters")
#pragma comment(linker, "/alternatename:?_Src@?3??_Getffld@?$num_get@GV?$istreambuf_iterator@GU?$char_traits@G@std@@@std@@@std@@ABAHPADAAV?$istreambuf_iterator@GU?$char_traits@G@std@@@3@1AAVios_base@3@PAH@Z@4QBDB=_raven_number_letters")
#pragma comment(linker, "/alternatename:?_Src@?3??_Getffld@?$num_get@_WV?$istreambuf_iterator@_WU?$char_traits@_W@std@@@std@@@std@@ABAHPADAAV?$istreambuf_iterator@_WU?$char_traits@_W@std@@@3@1AAVios_base@3@PAH@Z@4QBDB=_raven_number_letters")
#else
#pragma comment(linker, "/alternatename:?_Orphan_all@_Container_base0@std@@QEAAXXZ=raven_orphan_none")
#pragma comment(linker, "/alternatename:?_Src@?3??_Getffld@?$num_get@DV?$istreambuf_iterator@DU?$char_traits@D@std@@@std@@@std@@AEBAHPEADAEAV?$istreambuf_iterator@DU?$char_traits@D@std@@@3@1AEAVios_base@3@PEAH@Z@4QBDB=raven_number_letters")
#pragma comment(linker, "/alternatename:?_Src@?3??_Getffld@?$num_get@GV?$istreambuf_iterator@GU?$char_traits@G@std@@@std@@@std@@AEBAHPEADAEAV?$istreambuf_iterator@GU?$char_traits@G@std@@@3@1AEAVios_base@3@PEAH@Z@4QBDB=raven_number_letters")
#pragma comment(linker, "/alternatename:?_Src@?3??_Getffld@?$num_get@_WV?$istreambuf_iterator@_WU?$char_traits@_W@std@@@std@@@std@@AEBAHPEADAEAV?$istreambuf_iterator@_WU?$char_traits@_W@std@@@3@1AEAVios_base@3@PEAH@Z@4QBDB=raven_number_letters")
#endif
