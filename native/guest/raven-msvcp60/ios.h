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

class EXPORT ios_base {
public:
	enum _Fmtflags { skipws = 1, unitbuf = 2, uppercase = 4, showbase = 8, showpoint = 0x10, showpos = 0x20, left = 0x40, right = 0x80, internal = 0x100,
		dec = 0x200, oct = 0x400, hex = 0x800, scientific = 0x1000, fixed = 0x2000, boolalpha = 0x4000, adjustfield = 0x1c0, basefield = 0xe00,
		floatfield = 0x3000, _Fmtmask = 0x7fff, _Fmtzero = 0 };
	enum _Iostate { goodbit, eofbit, failbit, badbit = 4, _Statmask = 7 };
	enum _Openmode { in = 1, out = 2, ate = 4, app = 8, trunc = 16, binary = 32 };
	enum seekdir { beg, cur, end };
	enum event { erase_event, imbue_event, copyfmt_event };
	typedef void(__cdecl *event_callback)(event, ios_base &, int);

	class failure : public runtime_error {
	public:
		explicit failure(const string &text) : runtime_error(text) {}
		virtual ~failure() {}

	protected:
		virtual void _Doraise() const;
	};

	class EXPORT Init {
	public:
		Init();
		~Init();

	private:
		static int _Init_cnt;
	};

	ios_base(const ios_base &other) : stdstr_(0) { *this = other; }
	ios_base &operator=(const ios_base &other);
	virtual ~ios_base();
	operator void *() const { return fail() ? nullptr : const_cast<ios_base *>(this); }
	bool operator!() const { return fail(); }
	void clear(int state, bool again = false);
	void clear(short state) { clear(int(state), false); }
	int rdstate() const { return state_; }
	void setstate(int state, bool again = false)
	{
		if (state)
			clear(state_ | state, again);
	}
	void setstate(short state) { setstate(int(state), false); }
	bool good() const { return !state_; }
	bool eof() const { return (state_ & eofbit) != 0; }
	bool fail() const { return (state_ & (badbit | failbit)) != 0; }
	bool bad() const { return (state_ & badbit) != 0; }
	int exceptions() const { return except_; }
	void exceptions(int state)
	{
		except_ = state & _Statmask;
		clear(state_, false);
	}
	void exceptions(short state) { exceptions(int(state)); }
	int flags() const { return format_; }
	int flags(int format)
	{
		const int before = format_;
		format_ = format & _Fmtmask;
		return before;
	}
	int setf(int format)
	{
		const int before = format_;
		format_ |= format & _Fmtmask;
		return before;
	}
	int setf(int format, int mask)
	{
		const int before = format_;
		format_ = (format_ & ~mask) | (format & mask & _Fmtmask);
		return before;
	}
	void unsetf(int mask) { format_ &= ~mask; }
	streamsize precision() const { return precision_; }
	streamsize precision(int precision)
	{
		const int before = precision_;
		precision_ = precision;
		return before;
	}
	streamsize width() const { return width_; }
	streamsize width(streamsize width)
	{
		const streamsize before = width_;
		width_ = width;
		return before;
	}
	locale getloc() const { return locale_; }
	locale imbue(const locale &next);
	static int __cdecl xalloc();
	long &iword(int index) { return _Findarr(index).number; }
	void *&pword(int index) { return _Findarr(index).pointer; }
	void register_callback(event_callback told, int index);
	ios_base &copyfmt(const ios_base &other);
	static bool __cdecl sync_with_stdio(bool with);

protected:
	ios_base() : stdstr_(0) {}
	void _Init();
	void _Addstd();

private:
	struct _Iosarray {
		_Iosarray *next;
		int index;
		long number;
		void *pointer;
	};
	struct raven_listener {
		raven_listener *next;
		int index;
		event_callback told;
	};
	friend struct raven_streams;
	void _Callfns(event what);
	_Iosarray &_Findarr(int index);
	void _Tidy();

	int state_, except_, format_, precision_;
	streamsize width_;
	_Iosarray *words_;
	raven_listener *listeners_;
	locale locale_;
	size_t stdstr_;
	static int _Index;
	static bool _Sync;
};

template <class E, class T = char_traits<E>>
class EXPORT basic_streambuf {
public:
	typedef typename T::int_type I;
	typedef basic_streambuf<E, T> own;

	basic_streambuf(const own &other) = default;
	own &operator=(const own &other) = default;
	virtual ~basic_streambuf() {}
	streampos pubseekoff(streamoff offset, ios_base::seekdir way, int which = ios_base::in | ios_base::out) { return seekoff(offset, way, which); }
	streampos pubseekoff(streamoff offset, short way, short which) { return seekoff(offset, ios_base::seekdir(way), which); }
	streampos pubseekpos(streampos place, int which = ios_base::in | ios_base::out) { return seekpos(place, which); }
	streampos pubseekpos(streampos place, short which) { return seekpos(place, int(which)); }
	own *pubsetbuf(E *buffer, streamsize count) { return setbuf(buffer, count); }
	locale pubimbue(const locale &next)
	{
		const locale before = locale_;
		imbue(next);
		locale_ = next;
		return before;
	}
	locale getloc() { return locale_; }
	streamsize in_avail()
	{
		const streamsize left = raven_left();
		return left ? left : showmanyc();
	}
	int pubsync() { return sync(); }
	I sbumpc() { return raven_left() ? T::to_int_type(*_Gninc()) : uflow(); }
	I sgetc() { return raven_left() ? T::to_int_type(*gptr()) : underflow(); }
	streamsize sgetn(E *to, streamsize count) { return xsgetn(to, count); }
	I snextc() { return T::eq_int_type(T::eof(), sbumpc()) ? T::eof() : sgetc(); }
	I sputbackc(E letter)
	{
		return gptr() && eback() < gptr() && T::eq(letter, gptr()[-1]) ? T::to_int_type(*_Gndec()) : pbackfail(T::to_int_type(letter));
	}
	I sputc(E letter) { return pptr() && pptr() < epptr() ? T::to_int_type(*_Pninc() = letter) : overflow(T::to_int_type(letter)); }
	streamsize sputn(const E *from, streamsize count) { return xsputn(from, count); }
	void stossc()
	{
		if (raven_left())
			_Gninc();
		else
			uflow();
	}
	I sungetc() { return gptr() && eback() < gptr() ? T::to_int_type(*_Gndec()) : pbackfail(T::eof()); }

protected:
	basic_streambuf() { _Init(); }
	explicit basic_streambuf(_Uninitialized) : locale_(_Noinit) {}
	E *eback() const { return *read_first_; }
	E *gptr() const { return *read_next_; }
	E *egptr() const { return *read_next_ + *read_count_; }
	E *pbase() const { return *write_first_; }
	E *pptr() const { return *write_next_; }
	E *epptr() const { return *write_next_ + *write_count_; }
	void gbump(int count)
	{
		*read_count_ -= count;
		*read_next_ += count;
	}
	void pbump(int count)
	{
		*write_count_ -= count;
		*write_next_ += count;
	}
	void setg(E *first, E *next, E *last)
	{
		*read_first_ = first;
		*read_next_ = next;
		*read_count_ = int(last - next);
	}
	void setp(E *first, E *last) { setp(first, first, last); }
	void setp(E *first, E *next, E *last)
	{
		*write_first_ = first;
		*write_next_ = next;
		*write_count_ = int(last - next);
	}
	E *_Gndec()
	{
		++*read_count_;
		return --*read_next_;
	}
	E *_Gninc()
	{
		--*read_count_;
		return (*read_next_)++;
	}
	E *_Pninc()
	{
		--*write_count_;
		return (*write_next_)++;
	}
	void _Init()
	{
		_Init(&first_read_, &next_read_, &left_read_, &first_write_, &next_write_, &left_write_);
		setp(nullptr, nullptr);
		setg(nullptr, nullptr, nullptr);
	}
	void _Init(E **read_first, E **read_next, int *read_count, E **write_first, E **write_next, int *write_count)
	{
		read_first_ = read_first;
		write_first_ = write_first;
		read_next_ = read_next;
		write_next_ = write_next;
		read_count_ = read_count;
		write_count_ = write_count;
	}
	virtual I overflow(I = T::eof()) { return T::eof(); }
	virtual I pbackfail(I = T::eof()) { return T::eof(); }
	virtual int showmanyc() { return 0; }
	virtual I underflow() { return T::eof(); }
	virtual I uflow() { return T::eq_int_type(T::eof(), underflow()) ? T::eof() : T::to_int_type(*_Gninc()); }
	virtual streamsize xsgetn(E *to, streamsize count)
	{
		streamsize done = 0;
		while (count > 0) {
			streamsize some = raven_left();
			if (some > 0) {
				if (count < some)
					some = count;
				T::copy(to, gptr(), some);
				gbump(int(some));
			} else {
				const I letter = uflow();
				if (T::eq_int_type(T::eof(), letter))
					break;
				*to = T::to_char_type(letter);
				some = 1;
			}
			to += some;
			done += some;
			count -= some;
		}
		return done;
	}
	virtual streamsize xsputn(const E *from, streamsize count)
	{
		streamsize done = 0;
		while (count > 0) {
			streamsize some = pptr() ? epptr() - pptr() : 0;
			if (some > 0) {
				if (count < some)
					some = count;
				T::copy(pptr(), from, some);
				pbump(int(some));
			} else {
				if (T::eq_int_type(T::eof(), overflow(T::to_int_type(*from))))
					break;
				some = 1;
			}
			from += some;
			done += some;
			count -= some;
		}
		return done;
	}
	virtual streampos seekoff(streamoff, ios_base::seekdir, int = ios_base::in | ios_base::out) { return streampos(-1); }
	virtual streampos seekpos(streampos, int = ios_base::in | ios_base::out) { return streampos(-1); }
	virtual own *setbuf(E *, streamsize) { return this; }
	virtual int sync() { return 0; }
	virtual void imbue(const locale &) {}

private:
	streamsize raven_left() const { return gptr() && *read_count_ > 0 ? *read_count_ : 0; }

	E *first_read_, *first_write_;
	E **read_first_, **write_first_;
	E *next_read_, *next_write_;
	E **read_next_, **write_next_;
	int left_read_, left_write_;
	int *read_count_, *write_count_;
	locale locale_;
};

template <class E, class T>
class basic_ostream;

template <class E, class T = char_traits<E>>
class EXPORT basic_ios : public ios_base {
public:
	typedef basic_streambuf<E, T> buffer;
	typedef basic_ios<E, T> own;
	explicit basic_ios(buffer *with) { init(with); }
	basic_ios(const own &other) = default;
	own &operator=(const own &other) = default;
	virtual ~basic_ios() {}
	void clear(int state = 0, bool again = false) { ios_base::clear(buffer_ ? state : state | badbit, again); }
	void clear(short state) { clear(int(state)); }
	void setstate(int state, bool again = false)
	{
		if (state)
			clear(rdstate() | state, again);
	}
	void setstate(short state) { setstate(int(state)); }
	own &copyfmt(const own &other)
	{
		tied_ = other.tied_;
		fill_ = other.fill_;
		ios_base::copyfmt(other);
		return *this;
	}
	basic_ostream<E, T> *tie() const { return tied_; }
	basic_ostream<E, T> *tie(basic_ostream<E, T> *next)
	{
		basic_ostream<E, T> *const before = tied_;
		tied_ = next;
		return before;
	}
	buffer *rdbuf() const { return buffer_; }
	buffer *rdbuf(buffer *next)
	{
		buffer *const before = buffer_;
		buffer_ = next;
		clear();
		return before;
	}
	locale imbue(const locale &next)
	{
		if (rdbuf())
			rdbuf()->pubimbue(next);
		return ios_base::imbue(next);
	}
	E fill() const { return fill_; }
	E fill(E next)
	{
		const E before = fill_;
		fill_ = next;
		return before;
	}
	char narrow(E letter, char other = '\0') const { return use_facet<ctype<E>>(getloc()).narrow(letter, other); }
	E widen(char letter) const { return use_facet<ctype<E>>(getloc()).widen(letter); }

protected:
	basic_ios() {}
	void init(buffer *with = nullptr, bool standard = false)
	{
		_Init();
		buffer_ = with;
		tied_ = nullptr;
		fill_ = widen(' ');
		if (!buffer_)
			setstate(badbit);
		if (standard)
			_Addstd();
	}

private:
	buffer *buffer_;
	basic_ostream<E, T> *tied_;
	E fill_;
};

template <class E, class T = char_traits<E>>
class istreambuf_iterator : public iterator<input_iterator_tag, E, typename T::int_type> {
public:
	typedef basic_streambuf<E, T> buffer;
	istreambuf_iterator(buffer *from = nullptr) : buffer_(from), got_(!from) {}
	E operator*() const
	{
		peek();
		return value_;
	}
	istreambuf_iterator &operator++()
	{
		if (!buffer_ || T::eq_int_type(T::eof(), buffer_->sbumpc())) {
			buffer_ = nullptr;
			got_ = true;
		} else
			got_ = false;
		return *this;
	}
	bool equal(const istreambuf_iterator &other) const
	{
		peek();
		other.peek();
		return !buffer_ == !other.buffer_;
	}
	friend bool operator==(const istreambuf_iterator &one, const istreambuf_iterator &two) { return one.equal(two); }
	friend bool operator!=(const istreambuf_iterator &one, const istreambuf_iterator &two) { return !one.equal(two); }

private:
	void peek() const
	{
		if (got_)
			return;
		const typename T::int_type letter = buffer_ ? buffer_->sgetc() : T::eof();
		if (T::eq_int_type(T::eof(), letter))
			buffer_ = nullptr;
		else
			value_ = T::to_char_type(letter);
		got_ = true;
	}
	mutable buffer *buffer_;
	mutable bool got_;
	mutable E value_;
};

template <class E, class T = char_traits<E>>
class ostreambuf_iterator : public iterator<output_iterator_tag, void, void> {
public:
	typedef basic_streambuf<E, T> buffer;
	ostreambuf_iterator(buffer *to) : failed_(false), buffer_(to) {}
	void put(E letter)
	{
		if (!buffer_ || T::eq_int_type(T::eof(), buffer_->sputc(letter)))
			failed_ = true;
	}
	bool failed() const { return failed_; }

private:
	bool failed_;
	buffer *buffer_;
};

}
