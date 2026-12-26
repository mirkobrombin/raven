/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Complex numbers of the C++ library of Visual C++ 6, as templates and as the plain functions its first programs import. */
#include "operators.h"

extern "C" {
short __cdecl _Exp(double *, double, short);
short __cdecl _FExp(float *, float, short);
short __cdecl _LExp(long double *, long double, short);
double __cdecl _Cosh(double, double);
double __cdecl _Sinh(double, double);
short __cdecl _Dtest(double *);
union raven_number {
	unsigned __int64 bits;
	double value;
};
extern const raven_number _Inf, _Nan;
}

/* Numbers inside the functions of Windows' library, which it lists by their places there. */
#define INNER(kind, N) \
	extern const N raven_##kind##_log_ten = static_cast<N>(0.43429448190325182765), raven_##kind##_rest_of_root = static_cast<N>(4.8801688724209698079e-05), \
				raven_##kind##_high_root = static_cast<N>(2.4142), raven_##kind##_low_root = static_cast<N>(1.3562373095048763e-05);
extern "C" {
INNER(float, float)
INNER(double, double)
INNER(long, long double)
}

namespace std {

template <class N>
struct raven_exponential;
template <>
struct raven_exponential<float> {
	static short run(float *value, float factor, short power) { return _FExp(value, factor, power); }
};
template <>
struct raven_exponential<double> {
	static short run(double *value, double factor, short power) { return _Exp(value, factor, power); }
};
template <>
struct raven_exponential<long double> {
	static short run(long double *value, long double factor, short power) { return _LExp(value, factor, power); }
};

/* The functions of C for each kind of number. */
template <class N>
class EXPORT _Ctr {
public:
	_Ctr() = default;
	_Ctr(const _Ctr &) = default;
	_Ctr &operator=(const _Ctr &) = default;
	_Ctr &operator=(_Ctr &&) = default;
	static N __cdecl _Cosh(N value, N factor) { return N(::_Cosh(value, factor)); }
	static short __cdecl _Exp(N *value, N factor, short power) { return raven_exponential<N>::run(value, factor, power); }
	static N __cdecl _Infv(N) { return N(_Inf.value); }
	static bool __cdecl _Isinf(N value)
	{
		double wide = value;
		return _Dtest(&wide) == 1;
	}
	static bool __cdecl _Isnan(N value)
	{
		double wide = value;
		return _Dtest(&wide) == 2;
	}
	static N __cdecl _Nanv(N) { return N(_Nan.value); }
	static N __cdecl _Sinh(N value, N factor) { return N(::_Sinh(value, factor)); }
	static N __cdecl atan2(N y, N x) { return N(::atan2(y, x)); }
	static N __cdecl cos(N value) { return N(::cos(value)); }
	static N __cdecl exp(N value) { return N(::exp(value)); }
	static N __cdecl ldexp(N value, int power) { return N(::ldexp(value, power)); }
	static N __cdecl log(N value) { return N(::log(value)); }
	static N __cdecl pow(N value, N power) { return N(::pow(value, power)); }
	static N __cdecl sin(N value) { return N(::sin(value)); }
	static N __cdecl sqrt(N value) { return N(::sqrt(value)); }
};

template <class N>
class complex;

template <class N>
class EXPORT _Complex_base : public _Ctr<N> {
public:
	_Complex_base(const N &real, const N &imaginary) : real_(real), imaginary_(imaginary) {}
	_Complex_base(const _Complex_base &) = default;
	_Complex_base &operator=(const _Complex_base &) = default;
	_Complex_base &operator=(_Complex_base &&) = default;
	_Complex_base &operator+=(const N &other)
	{
		real_ = real_ + other;
		return *this;
	}
	_Complex_base &operator-=(const N &other)
	{
		real_ = real_ - other;
		return *this;
	}
	_Complex_base &operator*=(const N &other)
	{
		real_ = real_ * other;
		imaginary_ = imaginary_ * other;
		return *this;
	}
	_Complex_base &operator/=(const N &other)
	{
		real_ = real_ / other;
		imaginary_ = imaginary_ / other;
		return *this;
	}
	N real(const N &value) { return real_ = value; }
	N imag(const N &value) { return imaginary_ = value; }
	N real() const { return real_; }
	N imag() const { return imaginary_; }

protected:
	N real_, imaginary_;
};

#define COMPLEX(N, One, Two) \
	template <> \
	class EXPORT complex<N> : public _Complex_base<N> { \
	public: \
		complex(const N &real = 0, const N &imaginary = 0) : _Complex_base<N>(real, imaginary) {} \
		explicit complex(const complex<One> &); \
		explicit complex(const complex<Two> &); \
		complex(const complex &) = default; \
		complex &operator=(const complex &) = default; \
		complex &operator=(complex &&) = default; \
		complex &operator=(const N &value) \
		{ \
			real_ = value; \
			imaginary_ = 0; \
			return *this; \
		} \
	};
COMPLEX(float, double, long double)
COMPLEX(double, float, long double)
COMPLEX(long double, float, double)
#undef COMPLEX
#define CONVERTS(N, M) \
	complex<N>::complex(const complex<M> &other) : _Complex_base<N>(static_cast<N>(other.real()), static_cast<N>(other.imag())) {}
CONVERTS(float, double)
CONVERTS(float, long double)
CONVERTS(double, float)
CONVERTS(double, long double)
CONVERTS(long double, float)
CONVERTS(long double, double)
#undef CONVERTS

template <class N, class M>
complex<N> &__cdecl operator+=(complex<N> &one, const complex<M> &two)
{
	const N real = one.real() + N(two.real()), imaginary = one.imag() + N(two.imag());
	one.real(real);
	one.imag(imaginary);
	return one;
}
template <class N, class M>
complex<N> &__cdecl operator-=(complex<N> &one, const complex<M> &two)
{
	const N real = one.real() - N(two.real()), imaginary = one.imag() - N(two.imag());
	one.real(real);
	one.imag(imaginary);
	return one;
}
template <class N, class M>
complex<N> &__cdecl operator*=(complex<N> &one, const complex<M> &two)
{
	const N x = N(two.real()), y = N(two.imag()), real = one.real() * x - one.imag() * y, imaginary = one.real() * y + one.imag() * x;
	one.real(real);
	one.imag(imaginary);
	return one;
}
template <class N, class M>
complex<N> &__cdecl operator/=(complex<N> &one, const complex<M> &two)
{
	typedef _Ctr<N> C;
	const N x = N(two.real()), y = N(two.imag()), real = one.real(), imaginary = one.imag();
	const N x_size = x < 0 ? -x : x, y_size = y < 0 ? -y : y;
	if (C::_Isnan(x) || C::_Isnan(y)) {
		one.real(C::_Nanv(x));
		one.imag(one.real());
	} else if (y_size < x_size) {
		const N part = y / x, whole = x + part * y;
		one.real((real + imaginary * part) / whole);
		one.imag((imaginary - real * part) / whole);
	} else if (!y) {
		one.real(C::_Nanv(y));
		one.imag(one.real());
	} else {
		const N part = x / y, whole = y + part * x;
		one.real((real * part + imaginary) / whole);
		one.imag((imaginary * part - real) / whole);
	}
	return one;
}

#define OPERATION(sign) \
	template <class N> \
	complex<N> __cdecl operator sign(const complex<N> &one, const complex<N> &two) \
	{ \
		complex<N> made(one); \
		return operator sign##=<N, N>(made, two); \
	} \
	template <class N> \
	complex<N> __cdecl operator sign(const complex<N> &one, const N &two) \
	{ \
		complex<N> made(one); \
		static_cast<_Complex_base<N> &>(made) sign##= two; \
		return made; \
	} \
	template <class N> \
	complex<N> __cdecl operator sign(const N &one, const complex<N> &two) \
	{ \
		complex<N> made(one); \
		return operator sign##=<N, N>(made, two); \
	}
OPERATION(+)
OPERATION(-)
OPERATION(*)
OPERATION(/)
#undef OPERATION

template <class N>
complex<N> __cdecl operator+(const complex<N> &one)
{
	return one;
}
template <class N>
complex<N> __cdecl operator-(const complex<N> &one)
{
	return complex<N>(-one.real(), -one.imag());
}
template <class N>
bool __cdecl operator==(const complex<N> &one, const complex<N> &two)
{
	return one.real() == two.real() && one.imag() == two.imag();
}
template <class N>
bool __cdecl operator==(const complex<N> &one, const N &two)
{
	return one.real() == two && one.imag() == 0;
}
template <class N>
bool __cdecl operator==(const N &one, const complex<N> &two)
{
	return one == two.real() && two.imag() == 0;
}
template <class N>
bool __cdecl operator!=(const complex<N> &one, const complex<N> &two)
{
	return !operator==<N>(one, two);
}
template <class N>
bool __cdecl operator!=(const complex<N> &one, const N &two)
{
	return !operator==<N>(one, two);
}
template <class N>
bool __cdecl operator!=(const N &one, const complex<N> &two)
{
	return !operator==<N>(one, two);
}

/* The size as a number and a power of two that goes with it, so that large parts do not go out of range when they are squared. */
template <class N>
N __cdecl _Fabs(const complex<N> &value, int *power)
{
	typedef _Ctr<N> C;
	N one = value.real(), two = value.imag();
	*power = 0;
	if (C::_Isnan(one))
		return one;
	if (C::_Isnan(two))
		return two;
	one = one < 0 ? -one : one;
	two = two < 0 ? -two : two;
	if (C::_Isinf(one))
		return one;
	if (C::_Isinf(two))
		return two;
	if (one < two) {
		const N other = one;
		one = two;
		two = other;
	}
	if (!one)
		return one;
	if (one >= 1) {
		*power = 2;
		one = one * N(0.25);
		two = two * N(0.25);
	} else {
		*power = -4;
		one = one * 16;
		two = two * 16;
	}
	const N part = two / one;
	return one * C::sqrt(1 + part * part);
}
template <class N>
N __cdecl abs(const complex<N> &value)
{
	int power;
	const N size = _Fabs<N>(value, &power);
	return _Ctr<N>::ldexp(size, power);
}
template <class N>
N __cdecl arg(const complex<N> &value)
{
	return _Ctr<N>::atan2(value.imag(), value.real());
}
template <class N>
N __cdecl norm(const complex<N> &value)
{
	return value.real() * value.real() + value.imag() * value.imag();
}
template <class N>
N __cdecl real(const complex<N> &value)
{
	return value.real();
}
template <class N>
N __cdecl imag(const complex<N> &value)
{
	return value.imag();
}
template <class N>
complex<N> __cdecl conj(const complex<N> &value)
{
	return complex<N>(value.real(), -value.imag());
}
template <class N>
complex<N> __cdecl polar(const N &size, const N &angle)
{
	return complex<N>(size * _Ctr<N>::cos(angle), size * _Ctr<N>::sin(angle));
}
template <class N>
complex<N> __cdecl polar(const N &size)
{
	return complex<N>(size, 0);
}
template <class N>
complex<N> __cdecl cos(const complex<N> &value)
{
	typedef _Ctr<N> C;
	return complex<N>(C::_Cosh(value.imag(), C::cos(value.real())), -C::_Sinh(value.imag(), C::sin(value.real())));
}
template <class N>
complex<N> __cdecl sin(const complex<N> &value)
{
	typedef _Ctr<N> C;
	return complex<N>(C::_Cosh(value.imag(), C::sin(value.real())), C::_Sinh(value.imag(), C::cos(value.real())));
}
template <class N>
complex<N> __cdecl cosh(const complex<N> &value)
{
	typedef _Ctr<N> C;
	return complex<N>(C::_Cosh(value.real(), C::cos(value.imag())), C::_Sinh(value.real(), C::sin(value.imag())));
}
template <class N>
complex<N> __cdecl sinh(const complex<N> &value)
{
	typedef _Ctr<N> C;
	return complex<N>(C::_Sinh(value.real(), C::cos(value.imag())), C::_Cosh(value.real(), C::sin(value.imag())));
}
template <class N>
complex<N> __cdecl exp(const complex<N> &value)
{
	typedef _Ctr<N> C;
	N real = value.real(), imaginary = value.real();
	C::_Exp(&real, C::cos(value.imag()), 0);
	C::_Exp(&imaginary, C::sin(value.imag()), 0);
	return complex<N>(real, imaginary);
}
template <class N>
complex<N> __cdecl log(const complex<N> &value)
{
	typedef _Ctr<N> C;
	int power;
	const N angle = C::atan2(value.imag(), value.real()), size = _Fabs<N>(value, &power);
	return complex<N>(!size ? -C::_Infv(size) : C::log(size) + power * N(0.69314718055994530942), angle);
}
template <class N>
complex<N> __cdecl log10(const complex<N> &value)
{
	const complex<N> natural = log<N>(value);
	return complex<N>(natural.real() * N(0.43429448190325182765), natural.imag() * N(0.43429448190325182765));
}
template <class N>
complex<N> __cdecl pow(const complex<N> &value, const N &power)
{
	typedef _Ctr<N> C;
	if (!value.imag()) {
		if (value.real() >= 0)
			return complex<N>(C::pow(value.real(), power), 0);
	} else if (!power)
		return complex<N>(1, 0);
	const complex<N> natural = log<N>(value);
	return exp<N>(complex<N>(power * natural.real(), power * natural.imag()));
}
template <class N>
complex<N> __cdecl pow(const complex<N> &value, int power)
{
	complex<N> square = value, made(1);
	for (unsigned int left = power < 0 ? 0u - power : power; left; left >>= 1) {
		if (left & 1)
			operator*=<N, N>(made, square);
		if (left > 1)
			operator*=<N, N>(square, square);
	}
	return power < 0 ? operator/<N>(complex<N>(1), made) : made;
}
template <class N>
complex<N> __cdecl pow(const N &value, const complex<N> &power)
{
	typedef _Ctr<N> C;
	if (!power.imag())
		return complex<N>(C::pow(value, power.real()), 0);
	if (!value)
		return complex<N>(0, 0);
	const complex<N> natural(C::log(value < 0 ? -value : value), value < 0 ? N(3.14159265358979323846) : 0);
	return exp<N>(operator*<N>(power, natural));
}
template <class N>
complex<N> __cdecl pow(const complex<N> &value, const complex<N> &power)
{
	if (!power.imag())
		return pow<N>(value, power.real());
	if (!value.imag())
		return pow<N>(value.real(), power);
	return exp<N>(operator*<N>(power, log<N>(value)));
}
template <class N>
complex<N> __cdecl sqrt(const complex<N> &value)
{
	typedef _Ctr<N> C;
	int power;
	const N size = _Fabs<N>(value, &power);
	if (!size)
		return complex<N>(0, 0);
	/* The power is even, so half of it is the power of the root. */
	const N part = C::ldexp(value.real() < 0 ? -value.real() : value.real(), -power), root = C::ldexp(C::sqrt(2 * (part + size)), power / 2 - 1);
	if (value.real() >= 0)
		return complex<N>(root, value.imag() / (2 * root));
	const N imaginary = value.imag() < 0 ? -value.imag() : value.imag();
	return complex<N>(imaginary / (2 * root), value.imag() < 0 ? -root : root);
}

/* Read as (real, imaginary), (real) or real. */
template <class E, class T, class N>
basic_istream<E, T> &__cdecl operator>>(basic_istream<E, T> &from, complex<N> &value)
{
	E letter = E(0);
	long double real, imaginary = 0;
	if (operator>><E, T>(from, letter) && letter != E('(')) {
		from.putback(letter);
		from >> real;
	} else if (from >> real && operator>><E, T>(from, letter) && letter != E(',')) {
		if (letter != E(')')) {
			from.putback(letter);
			from.clear(ios_base::failbit);
		}
	} else if (from >> imaginary && operator>><E, T>(from, letter) && letter != E(')')) {
		from.putback(letter);
		from.clear(ios_base::failbit);
	}
	if (!from.fail())
		value = complex<N>(N(real), N(imaginary));
	return from;
}
template <class E, class T, class N>
basic_ostream<E, T> &__cdecl operator<<(basic_ostream<E, T> &to, const complex<N> &value)
{
	basic_ostringstream<E, T, allocator<E>> made;
	made.flags(to.flags());
	made.imbue(to.getloc());
	made.precision(int(to.precision()));
	operator<<<E, T>(made, E('('));
	made << value.real();
	operator<<<E, T>(made, E(','));
	made << value.imag();
	operator<<<E, T>(made, E(')'));
	const basic_string<E, T, allocator<E>> text = made.str();
	return operator<<<E, T>(to, text.c_str());
}

template class EXPORT _Ctr<float>;
template class EXPORT _Ctr<double>;
template class EXPORT _Ctr<long double>;
template class EXPORT _Complex_base<float>;
template class EXPORT _Complex_base<double>;
template class EXPORT _Complex_base<long double>;

typedef basic_istream<char> input;
typedef basic_ostream<char> output;
typedef basic_istream<wchar_t> wide_input;
typedef basic_ostream<wchar_t> wide_output;
typedef char_traits<char> R;
typedef char_traits<wchar_t> W;

/* Each function under its two names: ONE(result, name, parameters, arguments). */
#define ONE(N, result, name, parameters, arguments) \
	template EXPORT result __cdecl name<N> parameters; \
	EXPORT result __cdecl name parameters { return name<N> arguments; }
#define TWO(N, result, name, parameters, arguments) \
	template EXPORT result __cdecl name<N, N> parameters; \
	EXPORT result __cdecl name parameters { return name<N, N> arguments; }
#define ARITHMETIC(N, sign) \
	ONE(N, complex<N>, operator sign, (const complex<N> &one, const complex<N> &two), (one, two)) \
	ONE(N, complex<N>, operator sign, (const complex<N> &one, const N &two), (one, two)) \
	ONE(N, complex<N>, operator sign, (const N &one, const complex<N> &two), (one, two)) \
	TWO(N, complex<N> &, operator sign##=, (complex<N> & one, const complex<N> &two), (one, two))
#define EQUALITY(N, sign) \
	ONE(N, bool, operator sign, (const complex<N> &one, const complex<N> &two), (one, two)) \
	ONE(N, bool, operator sign, (const complex<N> &one, const N &two), (one, two)) \
	ONE(N, bool, operator sign, (const N &one, const complex<N> &two), (one, two))
#define STREAMED(N, E, T, from_type, to_type) \
	template EXPORT from_type &__cdecl operator>><E, T, N>(from_type &, complex<N> &); \
	template EXPORT to_type &__cdecl operator<<<E, T, N>(to_type &, const complex<N> &); \
	EXPORT from_type &__cdecl operator>>(from_type &from, complex<N> &value) { return operator>><E, T, N>(from, value); } \
	EXPORT to_type &__cdecl operator<<(to_type &to, const complex<N> &value) { return operator<<<E, T, N>(to, value); }
#define FUNCTIONS(N) \
	ARITHMETIC(N, +) \
	ARITHMETIC(N, -) \
	ARITHMETIC(N, *) \
	ARITHMETIC(N, /) \
	ONE(N, complex<N>, operator+, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, operator-, (const complex<N> &one), (one)) \
	EQUALITY(N, ==) \
	EQUALITY(N, !=) \
	ONE(N, N, _Fabs, (const complex<N> &one, int *power), (one, power)) \
	ONE(N, N, abs, (const complex<N> &one), (one)) \
	ONE(N, N, arg, (const complex<N> &one), (one)) \
	ONE(N, N, norm, (const complex<N> &one), (one)) \
	ONE(N, N, real, (const complex<N> &one), (one)) \
	ONE(N, N, imag, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, conj, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, polar, (const N &one, const N &two), (one, two)) \
	ONE(N, complex<N>, polar, (const N &one), (one)) \
	ONE(N, complex<N>, cos, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, cosh, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, exp, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, log, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, log10, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, pow, (const complex<N> &one, const complex<N> &two), (one, two)) \
	ONE(N, complex<N>, pow, (const complex<N> &one, const N &two), (one, two)) \
	ONE(N, complex<N>, pow, (const complex<N> &one, int two), (one, two)) \
	ONE(N, complex<N>, pow, (const N &one, const complex<N> &two), (one, two)) \
	ONE(N, complex<N>, sin, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, sinh, (const complex<N> &one), (one)) \
	ONE(N, complex<N>, sqrt, (const complex<N> &one), (one)) \
	STREAMED(N, char, R, input, output) \
	STREAMED(N, wchar_t, W, wide_input, wide_output)
FUNCTIONS(float)
FUNCTIONS(double)
FUNCTIONS(long double)

}
