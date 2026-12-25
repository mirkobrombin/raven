/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Locales as lists of their parts, and the C library's locale while a part is made. */
#include "money.h"

enum { LC_ALL = 0, LC_LAST = 5 };

namespace std {

_Locinfo::_Locinfo(const char *name) : before_(setlocale(LC_ALL, nullptr))
{
	const char *const now = name ? setlocale(LC_ALL, name) : nullptr;
	now_ = now ? now : "*";
}

_Locinfo::_Locinfo(int categories, const char *name) : before_(setlocale(LC_ALL, nullptr)) { _Addcats(categories, name); }

_Locinfo::~_Locinfo() { setlocale(LC_ALL, before_.c_str()); }

_Locinfo &_Locinfo::_Addcats(int categories, const char *name)
{
	bool good = name && *name != '*';
	if (good && !categories)
		now_ = setlocale(LC_ALL, nullptr);
	else if (good && categories == locale::all)
		good = setlocale(LC_ALL, name) != nullptr;
	else if (good)
		for (int category = 1; category <= LC_LAST; ++category)
			if (categories & 1 << (category - 1) && !setlocale(category, name))
				good = false;
	now_ = good ? setlocale(LC_ALL, nullptr) : "*";
	return *this;
}

static const char *kept(string &in, char *names)
{
	if (names) {
		in = names;
		free(names);
	}
	return in.c_str();
}

const char *_Locinfo::_Getdays() const
{
	_Locinfo *const self = const_cast<_Locinfo *>(this);
	kept(self->days_, ::_Getdays());
	return days_.size() ? days_.c_str() : ":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:Thu:Thursday:Fri:Friday:Sat:Saturday";
}

const char *_Locinfo::_Getmonths() const
{
	_Locinfo *const self = const_cast<_Locinfo *>(this);
	kept(self->months_, ::_Getmonths());
	return months_.size() ? months_.c_str()
		: ":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:Jul:July:Aug:August:Sep:September:Oct:October:Nov:November:Dec:December";
}

int locale::id::_Id_cnt = 0;
locale::_Locimp *locale::_Locimp::_Clocptr = nullptr;
void locale::facet::raven_make_plain() { ::new (static_cast<void *>(this)) facet; }
locale::_Locimp *locale::_Locimp::_Global = nullptr;

locale::id::operator size_t()
{
	if (!id_) {
		_Lockit lock;
		if (!id_)
			id_ = ++_Id_cnt;
	}
	return id_;
}

void locale::facet::_Incref()
{
	_Lockit lock;
	if (references_ < size_t(-1))
		++references_;
}

locale::facet *locale::facet::_Decref()
{
	_Lockit lock;
	if (references_ && references_ < size_t(-1))
		--references_;
	return references_ ? nullptr : this;
}

static void release(locale::facet *part)
{
	if (part)
		delete part->_Decref();
}

locale::_Locimp::_Locimp(bool is_transparent)
	: facet(1), facets(nullptr), count(0), categories(none), transparent(is_transparent), name("*")
{
}

locale::_Locimp::_Locimp(const _Locimp &other)
	: facet(1), facets(nullptr), count(0), categories(other.categories), transparent(other.transparent), name(other.name)
{
	for (size_t place = other.count; place--;)
		if (other.facets[place])
			raven_add(other.facets[place], place);
}

locale::_Locimp::~_Locimp()
{
	for (size_t place = 0; place < count; ++place)
		release(facets[place]);
	operator delete(facets);
}

void locale::_Locimp::raven_add(facet *part, size_t place)
{
	_Lockit lock;
	if (count <= place) {
		const size_t room = place + 1 < 40 ? 40 : place + 1;
		facet **const made = static_cast<facet **>(operator new(room * sizeof(facet *)));
		memset(made, 0, room * sizeof(facet *));
		if (count)
			memcpy(made, facets, count * sizeof(facet *));
		operator delete(facets);
		facets = made;
		count = room;
	}
	part->_Incref();
	facet *const before = facets[place];
	facets[place] = part;
	release(before);
}

/* Makes one part, or takes that of another locale when the category is not wanted. */
template <class F>
static void add(locale::_Locimp &to, const _Locinfo &from, int categories, const locale::_Locimp *other)
{
	const size_t place = F::id;
	if (F::_Getcat() & categories)
		to.raven_add(new F(from), place);
	else if (other && place < other->count && other->facets[place])
		to.raven_add(other->facets[place], place);
}

template <class E>
static void add_all(locale::_Locimp &to, const _Locinfo &from, int categories, const locale::_Locimp *other)
{
	add<ctype<E>>(to, from, categories, other);
	add<num_get<E>>(to, from, categories, other);
	add<num_put<E>>(to, from, categories, other);
	add<numpunct<E>>(to, from, categories, other);
	add<collate<E>>(to, from, categories, other);
	add<messages<E>>(to, from, categories, other);
	add<money_get<E>>(to, from, categories, other);
	add<money_put<E>>(to, from, categories, other);
	add<moneypunct<E, false>>(to, from, categories, other);
	add<moneypunct<E, true>>(to, from, categories, other);
	add<time_get<E>>(to, from, categories, other);
	add<time_put<E>>(to, from, categories, other);
	add<codecvt<E, char, mbstate_t>>(to, from, categories, other);
}

void locale::_Locimp::raven_make(const _Locinfo &from, int wanted, const _Locimp *other)
{
	add_all<char>(*this, from, wanted, other);
	add_all<wchar_t>(*this, from, wanted, other);
	categories |= wanted;
	name = from._Getname();
}

locale::_Locimp *__cdecl locale::_Init()
{
	_Lockit lock;
	if (!_Locimp::_Global) {
		_Locimp *const made = new _Locimp;
		made->categories = all;
		made->name = "C";
		made->_Incref();
		_Locimp::_Clocptr = _Locimp::_Global = made;
	}
	return _Locimp::_Global;
}

void __cdecl locale::_Tidy() {}

locale::locale() : own_(_Init()) { own_->_Incref(); }

static void refuse() { throw runtime_error(string("bad locale name")); }
