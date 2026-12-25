/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What every stream of the C++ library of Visual C++ 6 has: its state and format, and the buffer its characters go through. */
#pragma once
#include "locale.h"

namespace std {

class EXPORT logic_error : public exception {
public:
	explicit logic_error(const string &text) : text_(text) {}
	logic_error(const logic_error &other) : exception(other), text_(other.text_) {}
	logic_error &operator=(const logic_error &) = default;
	virtual ~logic_error() {}
	virtual const char *what() const { return text_.c_str(); }

protected:
	virtual void _Doraise() const;

private:
	string text_;
};

class EXPORT runtime_error : public exception {
public:
	explicit runtime_error(const string &text) : text_(text) {}
	runtime_error(const runtime_error &other) : exception(other), text_(other.text_) {}
	runtime_error &operator=(const runtime_error &) = default;
	virtual ~runtime_error() {}
	virtual const char *what() const { return text_.c_str(); }

protected:
	virtual void _Doraise() const;

private:
	string text_;
};

#define KIND_OF_ERROR(name, base) \
	class EXPORT name : public base { \
	public: \
		explicit name(const string &text) : base(text) {} \
		name(const name &other) : base(other) {} \
		name &operator=(const name &) = default; \
		virtual ~name() {} \
\
	protected: \
		virtual void _Doraise() const; \
	};
KIND_OF_ERROR(domain_error, logic_error)
KIND_OF_ERROR(length_error, logic_error)
KIND_OF_ERROR(out_of_range, logic_error)
KIND_OF_ERROR(range_error, runtime_error)
KIND_OF_ERROR(overflow_error, runtime_error)
KIND_OF_ERROR(underflow_error, runtime_error)
#undef KIND_OF_ERROR

extern EXPORT const fpos_t _Fpz;

/* A place in a stream: what was asked for, and what the file says it is at. */
template <class S>
class fpos {
public:
	fpos(streamoff offset = 0) : offset_(offset), place_(0), state_(0) {}
	fpos(S state, fpos_t place) : offset_(0), place_(place), state_(state) {}
	S state() const { return state_; }
	fpos_t get_fpos_t() const { return place_; }
	operator streamoff() const { return offset_ + streamoff(place_); }

private:
	streamoff offset_;
	fpos_t place_;
	S state_;
};
typedef fpos<mbstate_t> streampos;
