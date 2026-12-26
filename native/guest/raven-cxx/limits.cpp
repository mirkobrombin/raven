// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The limits of numbers, which the library of 2010 exported as members of classes. The headers have them otherwise, so none is included here.

#if RAVEN_CXX_VERSION <= 100

#undef min
#undef max
#define LIMIT static constexpr
#define ANSWER static type __cdecl

namespace std {

enum float_denorm_style { denorm_indeterminate = -1, denorm_absent, denorm_present };
enum float_round_style { round_indeterminate = -1, round_toward_zero, round_to_nearest };

struct OLDER_EXPORT _Num_base {
	LIMIT float_denorm_style has_denorm = denorm_absent;
	LIMIT float_round_style round_style = round_toward_zero;
	LIMIT bool has_denorm_loss = false; LIMIT bool has_infinity = false; LIMIT bool has_quiet_NaN = false; LIMIT bool has_signaling_NaN = false;
	LIMIT bool is_bounded = false; LIMIT bool is_exact = false; LIMIT bool is_iec559 = false; LIMIT bool is_integer = false;
	LIMIT bool is_modulo = false; LIMIT bool is_signed = false; LIMIT bool is_specialized = false; LIMIT bool tinyness_before = false;
	LIMIT bool traps = false;
	LIMIT int digits = 0; LIMIT int digits10 = 0; LIMIT int max_digits10 = 0; LIMIT int max_exponent = 0; LIMIT int max_exponent10 = 0;
	LIMIT int min_exponent = 0; LIMIT int min_exponent10 = 0; LIMIT int radix = 0;
};

struct OLDER_EXPORT _Num_int_base : _Num_base {
	LIMIT bool is_bounded = true; LIMIT bool is_exact = true; LIMIT bool is_integer = true; LIMIT bool is_modulo = true;
	LIMIT bool is_specialized = true;
	LIMIT int radix = 2;
};

struct OLDER_EXPORT _Num_float_base : _Num_base {
	LIMIT float_denorm_style has_denorm = denorm_present;
	LIMIT float_round_style round_style = round_to_nearest;
	LIMIT bool has_denorm_loss = true; LIMIT bool has_infinity = true; LIMIT bool has_quiet_NaN = true; LIMIT bool has_signaling_NaN = true;
	LIMIT bool is_bounded = true; LIMIT bool is_exact = false; LIMIT bool is_iec559 = true; LIMIT bool is_integer = false;
	LIMIT bool is_modulo = false; LIMIT bool is_signed = true; LIMIT bool is_specialized = true; LIMIT bool tinyness_before = true;
	LIMIT bool traps = true;
	LIMIT int radix = 2;
};

template <class type>
class numeric_limits;

template <class type>
constexpr int bits = sizeof(type) * 8 - (type(-1) < type(0));

#define WHOLE_NUMBER(kind, smallest, largest) \
	template <> \
	class OLDER_EXPORT numeric_limits<kind> : public _Num_int_base { \
	public: \
		typedef kind type; \
		ANSWER min() noexcept { return smallest; } \
		ANSWER max() noexcept { return largest; } \
		ANSWER lowest() noexcept { return smallest; } \
		ANSWER epsilon() noexcept { return 0; } \
		ANSWER round_error() noexcept { return 0; } \
		ANSWER denorm_min() noexcept { return 0; } \
		ANSWER infinity() noexcept { return 0; } \
		ANSWER quiet_NaN() noexcept { return 0; } \
		ANSWER signaling_NaN() noexcept { return 0; } \
		LIMIT bool is_signed = type(-1) < type(0); \
		LIMIT int digits = bits<kind>; LIMIT int digits10 = bits<kind> * 301 / 1000; LIMIT int max_digits10 = 2 + digits10; \
	};

WHOLE_NUMBER(char, '\x80', '\x7f')
WHOLE_NUMBER(signed char, -128, 127)
WHOLE_NUMBER(unsigned char, 0, 0xff)
WHOLE_NUMBER(short, -32768, 32767)
WHOLE_NUMBER(unsigned short, 0, 0xffff)
WHOLE_NUMBER(wchar_t, 0, 0xffff)
WHOLE_NUMBER(int, -2147483647 - 1, 2147483647)
WHOLE_NUMBER(unsigned int, 0, 0xffffffff)
WHOLE_NUMBER(long, -2147483647L - 1, 2147483647L)
WHOLE_NUMBER(unsigned long, 0, 0xffffffff)
WHOLE_NUMBER(__int64, -9223372036854775807LL - 1, 9223372036854775807LL)
WHOLE_NUMBER(unsigned __int64, 0, 0xffffffffffffffff)

template <>
class OLDER_EXPORT numeric_limits<bool> : public _Num_int_base {
public:
	typedef bool type;
	ANSWER min() noexcept { return false; }
	ANSWER max() noexcept { return true; }
	ANSWER lowest() noexcept { return false; }
	ANSWER epsilon() noexcept { return false; }
	ANSWER round_error() noexcept { return false; }
	ANSWER denorm_min() noexcept { return false; }
	ANSWER infinity() noexcept { return false; }
	ANSWER quiet_NaN() noexcept { return false; }
	ANSWER signaling_NaN() noexcept { return false; }
	LIMIT bool is_modulo = false; LIMIT bool is_signed = false;
	LIMIT int digits = 1; LIMIT int digits10 = 0; LIMIT int max_digits10 = 0;
};
