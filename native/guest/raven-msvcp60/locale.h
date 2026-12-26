/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Locales of the C++ library of Visual C++ 6, and the parts of them that know characters: their classes, codes and order. */
#pragma once
#include "string.h"

/* The language and code page a part was made for; the table of character classes is the C library's, or a copy to be freed. */
struct _Collvec {
	unsigned long hand;
	unsigned int page;
};
struct _Ctypevec {
	unsigned long hand;
	unsigned int page;
	const short *table;
	int owned;
};
struct _Cvtvec {
	unsigned long hand;
	unsigned int page;
};

extern "C" {
EXPORT _Collvec __cdecl _Getcoll();
EXPORT _Ctypevec __cdecl _Getctype();
EXPORT _Cvtvec __cdecl _Getcvt();
EXPORT int __cdecl _Mbrtowc(wchar_t *, const char *, size_t, mbstate_t *, const _Cvtvec *);
EXPORT int __cdecl _Wcrtomb(char *, wchar_t, mbstate_t *, const _Cvtvec *);
EXPORT int __cdecl __Wcrtomb_lk(char *, wchar_t, mbstate_t *, const _Cvtvec *);
EXPORT int __cdecl _Strcoll(const char *, const char *, const char *, const char *, const _Collvec *);
EXPORT size_t __cdecl _Strxfrm(char *, char *, const char *, const char *, const _Collvec *);
EXPORT int __cdecl _Tolower(int, const _Ctypevec *);
EXPORT int __cdecl _Toupper(int, const _Ctypevec *);
}

/* The wide forms, which Windows keeps inside the library. */
short raven_wide_class(wchar_t letter);
wchar_t raven_wide_case(wchar_t letter, const _Ctypevec *how, bool upper);
int raven_wide_order(const wchar_t *first, const wchar_t *last, const wchar_t *other, const wchar_t *other_last);
size_t raven_wide_key(wchar_t *to, wchar_t *to_last, const wchar_t *first, const wchar_t *last);

namespace std {

class EXPORT _Timevec {
public:
	_Timevec(void *names = nullptr) : names_(names) {}
	_Timevec(const _Timevec &other) : names_(nullptr) { *this = other; }
	~_Timevec() { free(names_); }
	/* The names go to the copy, as only one may free them. */
	_Timevec &operator=(const _Timevec &other)
	{
		free(names_);
		names_ = other.names_;
		const_cast<_Timevec &>(other).names_ = nullptr;
		return *this;
	}
	void *_Getptr() const { return names_; }

private:
	void *names_;
};

/* While one of these lives the C library works in the locale named. */
class EXPORT _Locinfo {
public:
	_Locinfo(const char *name = "C");
	_Locinfo(int categories, const char *name);
	~_Locinfo();
	_Locinfo &_Addcats(int categories, const char *name);
	string _Getname() const { return now_; }
	_Collvec _Getcoll() const { return ::_Getcoll(); }
	_Ctypevec _Getctype() const { return ::_Getctype(); }
	_Cvtvec _Getcvt() const { return ::_Getcvt(); }
	const lconv *_Getlconv() const { return localeconv(); }
	_Timevec _Gettnames() const { return _Timevec(::_Gettnames()); }
	const char *_Getdays() const;
	const char *_Getmonths() const;
	const char *_Getfalse() const { return "false"; }
	const char *_Gettrue() const { return "true"; }
	const char *_Getno() const { return "no"; }
	const char *_Getyes() const { return "yes"; }

private:
	string days_, months_, before_, now_;
	_Lockit lock_;
};

class EXPORT locale {
public:
	typedef int category;
	enum { collate = 1, ctype = 2, monetary = 4, numeric = 8, time = 16, messages = 32, all = 63, none = 0 };

	class EXPORT id {
	public:
		constexpr id(size_t value = 0) : id_(value) {}
		id(const id &) = delete;
		id &operator=(const id &) = default;
		id &operator=(id &&) = default;
		operator size_t();

	private:
		size_t id_;
		static int _Id_cnt;
	};

	/* What makes a facet whose references nobody counted, for arrays of them. */
#ifdef _WIN64
#define FACET_CLOSURE "??_Ffacet@locale@std@@QEAAXXZ"
#else
#define FACET_CLOSURE "??_Ffacet@locale@std@@QAEXXZ"
#endif
	class EXPORT facet {
	public:
		static size_t __cdecl _Getcat() { return size_t(-1); }
		void _Incref();
		facet *_Decref();
		virtual ~facet() {}

	protected:
		explicit facet(size_t references = 0) : references_(references) {}

	public:
		void raven_make_plain() __asm__(FACET_CLOSURE);

	private:
		facet(const facet &) = delete;
		facet &operator=(const facet &) = delete;
		size_t references_;
	};

	class _Locimp : public facet {
	public:
		_Locimp(bool transparent = false);
		_Locimp(const _Locimp &other);
		void raven_add(facet *part, size_t place);
		void raven_make(const _Locinfo &from, int categories, const _Locimp *other);

		facet **facets;
		size_t count;
		int categories;
		bool transparent;
		string name;

	private:
		friend class locale;
		EXPORT static _Locimp *_Clocptr;
		EXPORT static _Locimp *_Global;

	protected:
		virtual ~_Locimp();
	};

	locale();
	explicit locale(_Uninitialized) {}
	locale(const locale &other) : own_(other.own_) { own_->_Incref(); }
	explicit locale(const char *name, int categories = all);
	locale(const locale &other, const char *name, int categories);
	locale(const locale &other, const locale &one, int categories);
	~locale();
	locale &operator=(const locale &other);
	locale &_Addfac(facet *part, size_t place, size_t categories);
	string name() const { return own_->name; }
	const facet *_Getfacet(size_t place, bool global) const;
	bool _Iscloc() const { return own_ == _Locimp::_Clocptr; }
	bool operator==(const locale &other) const { return own_ == other.own_ || raven_same_name(other); }
	bool operator!=(const locale &other) const { return !(*this == other); }
	bool operator()(const string &one, const string &two) const;
	static const locale &__cdecl classic();
	static locale __cdecl global(const locale &next);
	static locale __cdecl empty();

private:
	locale(_Locimp *own) : own_(own) {}
	bool raven_same_name(const locale &other) const;
	static _Locimp *__cdecl _Init();
	static void __cdecl _Tidy();
	_Locimp *own_;
};

/* The part of a locale of one class. One that is missing from the classic locale is made at its first use. */
template <class F>
const F &use_facet(const locale &from)
{
	static const locale::facet *kept;
	_Lockit lock;
	const locale::facet *found = from._Getfacet(F::id, true);
	if (!found && !(found = kept)) {
		F *const made = new F;
		made->_Incref();
		found = kept = made;
	}
	return *static_cast<const F *>(found);
}

class EXPORT ctype_base : public locale::facet {
public:
	enum { space = 0x48, print = 0x157, cntrl = 0x20, upper = 1, lower = 2, digit = 4, punct = 0x10, xdigit = 0x80, alpha = 0x103, alnum = 0x107,
		graph = 0x117 };
	typedef short mask;
	ctype_base(size_t references = 0) : facet(references) {}
	~ctype_base() {}
};

template <class E>
class ctype;

template <>
class EXPORT ctype<char> : public ctype_base {
public:
	static locale::id id;
	static const size_t table_size;

	explicit ctype(const short *table = nullptr, bool owned = false, size_t references = 0);
	explicit ctype(const _Locinfo &from, size_t references = 0) : ctype_base(references) { _Init(from); }
	bool is(short mask, char letter) const { return (how_.table[static_cast<unsigned char>(letter)] & mask) != 0; }
	const char *is(const char *first, const char *last, short *masks) const
	{
		for (; first != last; ++first)
			*masks++ = how_.table[static_cast<unsigned char>(*first)];
		return first;
	}
	const char *scan_is(short mask, const char *first, const char *last) const
	{
		while (first != last && !is(mask, *first))
			++first;
		return first;
	}
	const char *scan_not(short mask, const char *first, const char *last) const
	{
		while (first != last && is(mask, *first))
			++first;
		return first;
	}
	char tolower(char letter) const { return do_tolower(letter); }
	const char *tolower(char *first, const char *last) const { return do_tolower(first, last); }
	char toupper(char letter) const { return do_toupper(letter); }
	const char *toupper(char *first, const char *last) const { return do_toupper(first, last); }
	char widen(char letter) const { return letter; }
	const char *widen(const char *first, const char *last, char *to) const
	{
		memcpy(to, first, last - first);
		return last;
	}
	char narrow(char letter, char = 0) const { return letter; }
	const char *narrow(const char *first, const char *last, char, char *to) const { return widen(first, last, to); }
	static size_t __cdecl _Getcat() { return locale::ctype; }
	virtual ~ctype() { _Term_own(); }

protected:
	void _Init(const _Locinfo &from) { how_ = from._Getctype(); }
	virtual char do_tolower(char letter) const { return char(_Tolower(static_cast<unsigned char>(letter), &how_)); }
	virtual const char *do_tolower(char *first, const char *last) const
	{
		for (; first != last; ++first)
			*first = char(_Tolower(static_cast<unsigned char>(*first), &how_));
		return first;
	}
	virtual char do_toupper(char letter) const { return char(_Toupper(static_cast<unsigned char>(letter), &how_)); }
	virtual const char *do_toupper(char *first, const char *last) const
	{
		for (; first != last; ++first)
			*first = char(_Toupper(static_cast<unsigned char>(*first), &how_));
		return first;
	}
	const short *table() const { return how_.table; }
	static const short *__cdecl classic_table() { return _Cltab; }
	static void __cdecl _Term() {}

private:
	void _Term_own();
	_Ctypevec how_;
	static const short *_Cltab;
};

class EXPORT codecvt_base : public locale::facet {
public:
	enum result { ok, partial, error, noconv };
	codecvt_base(size_t references = 0) : facet(references) {}
	~codecvt_base() {}
	bool always_noconv() const { return do_always_noconv(); }
	int max_length() const { return do_max_length(); }
	int encoding() const { return do_encoding(); }

protected:
	virtual bool do_always_noconv() const { return true; }
	virtual int do_max_length() const { return 1; }
	virtual int do_encoding() const { return 1; }
};

template <class E, class B, class S>
class EXPORT codecvt : public codecvt_base {
public:
	static locale::id id;
	explicit codecvt(size_t references = 0) : codecvt_base(references) { how_ = ::_Getcvt(); }
	codecvt(const _Locinfo &from, size_t references = 0) : codecvt_base(references) { _Init(from); }
	int in(S &state, const B *first, const B *last, const B *&next, E *to, E *to_last, E *&to_next) const
	{
		return do_in(state, first, last, next, to, to_last, to_next);
	}
	int out(S &state, const E *first, const E *last, const E *&next, B *to, B *to_last, B *&to_next) const
	{
		return do_out(state, first, last, next, to, to_last, to_next);
	}
	int length(S &state, const E *first, const E *last, size_t most) const { return do_length(state, first, last, most); }
	static size_t __cdecl _Getcat() { return locale::ctype; }
	virtual ~codecvt() {}

protected:
	void _Init(const _Locinfo &from) { how_ = from._Getcvt(); }
	virtual int do_in(S &, const B *first, const B *, const B *&next, E *to, E *, E *&to_next) const
	{
		next = first;
		to_next = to;
		return noconv;
	}
	virtual int do_out(S &, const E *first, const E *, const E *&next, B *to, B *, B *&to_next) const
	{
		next = first;
		to_next = to;
		return noconv;
	}
	virtual int do_length(S &, const E *first, const E *last, size_t most) const { return int(most < size_t(last - first) ? most : last - first); }

private:
	_Cvtvec how_;
};

/* Wide characters are kept as the bytes of the code page. */
template <>
class EXPORT codecvt<wchar_t, char, mbstate_t> : public codecvt_base {
public:
	static locale::id id;
	explicit codecvt(size_t references = 0) : codecvt_base(references) { how_ = ::_Getcvt(); }
	codecvt(const _Locinfo &from, size_t references = 0) : codecvt_base(references) { _Init(from); }
	int in(int &state, const char *first, const char *last, const char *&next, wchar_t *to, wchar_t *to_last, wchar_t *&to_next) const
	{
		return do_in(state, first, last, next, to, to_last, to_next);
	}
	int out(int &state, const wchar_t *first, const wchar_t *last, const wchar_t *&next, char *to, char *to_last, char *&to_next) const
	{
		return do_out(state, first, last, next, to, to_last, to_next);
	}
	int length(int &state, const wchar_t *first, const wchar_t *last, size_t most) const { return do_length(state, first, last, most); }
	static size_t __cdecl _Getcat() { return locale::ctype; }
	virtual ~codecvt() {}

protected:
	void _Init(const _Locinfo &from) { how_ = from._Getcvt(); }
	virtual int do_in(int &, const char *, const char *, const char *&, wchar_t *, wchar_t *, wchar_t *&) const;
	virtual int do_out(int &, const wchar_t *, const wchar_t *, const wchar_t *&, char *, char *, char *&) const;
	virtual int do_length(int &, const wchar_t *, const wchar_t *, size_t) const;
	virtual bool do_always_noconv() const { return false; }
	virtual int do_max_length() const { return 5; }
	virtual int do_encoding() const { return 0; }

private:
	_Cvtvec how_;
};

template <>
class EXPORT ctype<wchar_t> : public ctype_base {
public:
	static locale::id id;
	explicit ctype(size_t references = 0) : ctype_base(references)
	{
		how_ = ::_Getctype();
		codes_ = ::_Getcvt();
	}
	ctype(const _Locinfo &from, size_t references = 0) : ctype_base(references) { _Init(from); }
	bool is(short mask, wchar_t letter) const { return do_is(mask, letter); }
	const wchar_t *is(const wchar_t *first, const wchar_t *last, short *masks) const { return do_is(first, last, masks); }
	const wchar_t *scan_is(short mask, const wchar_t *first, const wchar_t *last) const { return do_scan_is(mask, first, last); }
	const wchar_t *scan_not(short mask, const wchar_t *first, const wchar_t *last) const { return do_scan_not(mask, first, last); }
	wchar_t tolower(wchar_t letter) const { return do_tolower(letter); }
	const wchar_t *tolower(wchar_t *first, const wchar_t *last) const { return do_tolower(first, last); }
	wchar_t toupper(wchar_t letter) const { return do_toupper(letter); }
	const wchar_t *toupper(wchar_t *first, const wchar_t *last) const { return do_toupper(first, last); }
	wchar_t widen(char letter) const { return do_widen(letter); }
	const char *widen(const char *first, const char *last, wchar_t *to) const { return do_widen(first, last, to); }
	char narrow(wchar_t letter, char other = 0) const { return do_narrow(letter, other); }
	const wchar_t *narrow(const wchar_t *first, const wchar_t *last, char other, char *to) const { return do_narrow(first, last, other, to); }
	static size_t __cdecl _Getcat() { return locale::ctype; }
	virtual ~ctype();

protected:
	void _Init(const _Locinfo &from)
	{
		how_ = from._Getctype();
		codes_ = from._Getcvt();
	}
	virtual bool do_is(short mask, wchar_t letter) const;
	virtual const wchar_t *do_is(const wchar_t *first, const wchar_t *last, short *masks) const;
	virtual const wchar_t *do_scan_is(short mask, const wchar_t *first, const wchar_t *last) const
	{
		while (first != last && !is(mask, *first))
			++first;
		return first;
	}
	virtual const wchar_t *do_scan_not(short mask, const wchar_t *first, const wchar_t *last) const
	{
		while (first != last && is(mask, *first))
			++first;
		return first;
	}
	virtual wchar_t do_tolower(wchar_t letter) const;
	virtual const wchar_t *do_tolower(wchar_t *first, const wchar_t *last) const;
	virtual wchar_t do_toupper(wchar_t letter) const;
	virtual const wchar_t *do_toupper(wchar_t *first, const wchar_t *last) const;
	virtual wchar_t do_widen(char letter) const
	{
		mbstate_t state = 0;
		wchar_t wide;
		return _Mbrtowc(&wide, &letter, 1, &state, &codes_) < 0 ? static_cast<unsigned char>(letter) : wide;
	}
	virtual const char *do_widen(const char *first, const char *last, wchar_t *to) const
	{
		for (; first != last; ++first)
			*to++ = do_widen(*first);
		return first;
	}
	virtual char do_narrow(wchar_t letter, char other) const
	{
		mbstate_t state = 0;
		char bytes[8];
		return _Wcrtomb(bytes, letter, &state, &codes_) == 1 ? bytes[0] : other;
	}
	virtual const wchar_t *do_narrow(const wchar_t *first, const wchar_t *last, char other, char *to) const
	{
		for (; first != last; ++first)
			*to++ = do_narrow(*first, other);
		return first;
	}

private:
	_Ctypevec how_;
	_Cvtvec codes_;
};

inline int raven_order(const char *first, const char *last, const char *other, const char *other_last, const _Collvec *how)
{
	return _Strcoll(first, last, other, other_last, how);
}
inline int raven_order(const wchar_t *first, const wchar_t *last, const wchar_t *other, const wchar_t *other_last, const _Collvec *)
{
	return raven_wide_order(first, last, other, other_last);
}
inline size_t raven_key(char *to, char *to_last, const char *first, const char *last, const _Collvec *how) { return _Strxfrm(to, to_last, first, last, how); }
inline size_t raven_key(wchar_t *to, wchar_t *to_last, const wchar_t *first, const wchar_t *last, const _Collvec *)
{
	return raven_wide_key(to, to_last, first, last);
}

template <class E>
class EXPORT collate : public locale::facet {
public:
	typedef basic_string<E> text;
	static locale::id id;
	explicit collate(size_t references = 0) : facet(references) { how_ = ::_Getcoll(); }
	collate(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
	int compare(const E *first, const E *last, const E *other, const E *other_last) const { return do_compare(first, last, other, other_last); }
	text transform(const E *first, const E *last) const { return do_transform(first, last); }
	long hash(const E *first, const E *last) const { return do_hash(first, last); }
	static size_t __cdecl _Getcat() { return locale::collate; }
	virtual ~collate() {}

protected:
	void _Init(const _Locinfo &from) { how_ = from._Getcoll(); }
	virtual int do_compare(const E *first, const E *last, const E *other, const E *other_last) const
	{
		const int order = raven_order(first, last, other, other_last, &how_);
		return order < 0 ? -1 : order != 0;
	}
	virtual text do_transform(const E *first, const E *last) const
	{
		text made;
		for (size_t count = last - first; count;) {
			made.resize(count);
			E *const to = made.begin();
			count = raven_key(to, to + made.size(), first, last, &how_);
			if (count <= made.size()) {
				made.erase(count);
				break;
			}
		}
		return made;
	}
	virtual long do_hash(const E *first, const E *last) const
	{
		unsigned long value = 0;
		for (; first != last; ++first)
			value = (value << 8 | value >> 24) + *first;
		return long(value);
	}

private:
	_Collvec how_;
};

class EXPORT messages_base : public locale::facet {
public:
	typedef int catalog;
	explicit messages_base(size_t references = 0) : facet(references) {}
	~messages_base() {}
};

template <class E>
class EXPORT messages : public messages_base {
public:
	typedef basic_string<E> text;
	static locale::id id;
	explicit messages(size_t references = 0) : messages_base(references) { raven_name("no", "yes"); }
	messages(const _Locinfo &from, size_t references = 0) : messages_base(references) { _Init(from); }
	int open(const string &name, const locale &where) const { return do_open(name, where); }
	text get(int catalog, int set, int message, const text &other) const { return do_get(catalog, set, message, other); }
	void close(int catalog) const { do_close(catalog); }
	static size_t __cdecl _Getcat() { return locale::messages; }
	virtual ~messages()
	{
		operator delete(no_);
		operator delete(yes_);
	}

protected:
	void _Init(const _Locinfo &from) { raven_name(from._Getno(), from._Getyes()); }
	virtual int do_open(const string &, const locale &) const { return -1; }
	virtual text do_get(int, int, int, const text &other) const { return other; }
	virtual void do_close(int) const {}

private:
	void raven_name(const char *no, const char *yes);
	E *no_, *yes_;
};

}
