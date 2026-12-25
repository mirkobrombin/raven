/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The errors of the language itself, of which the C++ library of Visual C++ 6 has its own. */
#pragma once
#include "base.h"

namespace std {

class EXPORT bad_alloc : public exception {
public:
	bad_alloc() : exception("bad allocation") {}
	bad_alloc(const char *text) : exception(text) {}
	bad_alloc(const bad_alloc &) = default;
	bad_alloc &operator=(const bad_alloc &) = default;
	virtual ~bad_alloc() {}

protected:
	virtual void _Doraise() const;
};

#define KIND_OF_ERROR(name, text) \
	class EXPORT name : public exception { \
	public: \
		name(const char *said = text) : exception(said) {} \
		name(const name &) = default; \
		name &operator=(const name &) = default; \
		virtual ~name() {} \
\
	protected: \
		virtual void _Doraise() const; \
	};
KIND_OF_ERROR(bad_cast, "bad cast")
KIND_OF_ERROR(bad_typeid, "bad typeid")
KIND_OF_ERROR(bad_exception, "bad exception")
#undef KIND_OF_ERROR

class EXPORT __non_rtti_object : public bad_typeid {
public:
	__non_rtti_object(const char *text) : bad_typeid(text) {}
	__non_rtti_object(const __non_rtti_object &) = default;
	__non_rtti_object(__non_rtti_object &&) = default;
	__non_rtti_object &operator=(const __non_rtti_object &) = default;
	__non_rtti_object &operator=(__non_rtti_object &&) = default;
	virtual ~__non_rtti_object() {}
};

}
