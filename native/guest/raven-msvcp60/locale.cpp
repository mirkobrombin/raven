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
