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
