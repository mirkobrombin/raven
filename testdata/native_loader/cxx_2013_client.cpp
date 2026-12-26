// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What programs of Visual C++ 2013 see of msvcp120.dll, those of 2012 of msvcp110.dll and those of 2010 of msvcp100.dll: streams, numbers read and written, facets, files,
// the texts of errors, the listing of directories, locks and threads. scripts/provision-cxx.py builds it for each with the headers the library
// itself is built with. Each line says what happened; cxx_2013_lines.inc and the lists of the other years hold what the same program says with Microsoft's
// library, and without arguments the lines are compared.

#include <Windows.h>

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <typeinfo>
#include <vector>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef void *Handle;
struct Time {
	long long seconds;
	long nanoseconds;
};
struct ThreadId {
	void *handle;
	unsigned id;
};

// The newer headers declare some of these with other arguments, so the older ones are looked up.
template <class Function>
Function *found(const char *name)
{
	return reinterpret_cast<Function *>(GetProcAddress(GetModuleHandleW(RAVEN_CXX_VERSION == 80 ? L"msvcp80.dll" : RAVEN_CXX_VERSION == 90 ? L"msvcp90.dll" : RAVEN_CXX_VERSION == 100 ? L"msvcp100.dll" : RAVEN_CXX_VERSION == 110 ? L"msvcp110.dll" : L"msvcp120.dll"), name));
}

const auto Stod = found<double (const char *, char **, long)>("_Stod");
const auto Stodx = found<double (const char *, char **, long, int *)>("_Stodx");
const auto Stofx = found<float (const char *, char **, long, int *)>("_Stofx");
const auto Stolx = found<long (const char *, char **, int, int *)>("_Stolx");
const auto Stoulx = found<unsigned long (const char *, char **, int, int *)>("_Stoulx");
const auto Stollx = found<long long (const char *, char **, int, int *)>("_Stollx");
const auto Stoullx = found<unsigned long long (const char *, char **, int, int *)>("_Stoullx");
const auto Dtest = found<short (double *)>("_Dtest");
const auto Dscale = found<short (double *, long)>("_Dscale");
const auto Dunscale = found<short (short *, double *)>("_Dunscale");
const auto Exp = found<short (double *, double, short)>("_Exp");
const auto Cosh = found<double (double, double)>("_Cosh");
const auto Sinh = found<double (double, double)>("_Sinh");
const auto Poly = found<double (double, const double *, int)>("_Poly");
const auto Xp_setw = found<double *(double *, int, double)>("_Xp_setw");
const auto Xp_invx = found<double *(double *, int, double *)>("_Xp_invx");
const auto Xp_sqrtx = found<double *(double *, int, double *)>("_Xp_sqrtx");
const auto Xp_subx = found<double *(double *, int, const double *, int)>("_Xp_subx");
const auto Xp_mulx = found<double *(double *, int, const double *, int, double *)>("_Xp_mulx");
const auto Xp_getw = found<double (const double *, int)>("_Xp_getw");
const auto Mtx_init = found<int (Handle *, int)>("_Mtx_init");
const auto Mtx_destroy = found<void (Handle *)>("_Mtx_destroy");
const auto Mtx_lock = found<int (Handle *)>("_Mtx_lock");
const auto Mtx_trylock = found<int (Handle *)>("_Mtx_trylock");
const auto Mtx_timedlock = found<int (Handle *, const Time *)>("_Mtx_timedlock");
const auto Mtx_unlock = found<int (Handle *)>("_Mtx_unlock");
const auto Mtx_current_owns = found<int (Handle *)>("_Mtx_current_owns");
const auto Cnd_init = found<int (Handle *)>("_Cnd_init");
const auto Cnd_destroy = found<void (Handle *)>("_Cnd_destroy");
const auto Cnd_wait = found<int (Handle *, Handle *)>("_Cnd_wait");
const auto Cnd_timedwait = found<int (Handle *, Handle *, const Time *)>("_Cnd_timedwait");
const auto Cnd_signal = found<int (Handle *)>("_Cnd_signal");
const auto Cnd_broadcast = found<int (Handle *)>("_Cnd_broadcast");
const auto Tss_create = found<int (int *, void(__cdecl *)(void *))>("_Tss_create");
const auto Tss_delete = found<int (int)>("_Tss_delete");
const auto Tss_set = found<int (int, void *)>("_Tss_set");
const auto Tss_get = found<void *(int)>("_Tss_get");
const auto Thrd_create = found<int (ThreadId *, int(__cdecl *)(void *), void *)>("_Thrd_create");
const auto Thrd_join = found<int (ThreadId, int *)>("_Thrd_join");
const auto Thrd_detach = found<int (ThreadId)>("_Thrd_detach");
const auto Thrd_equal = found<int (ThreadId, ThreadId)>("_Thrd_equal");
const auto Thrd_current = found<ThreadId ()>("_Thrd_current");
const auto Call_once = found<void (int *, void(__cdecl *)())>("_Call_once");
const auto xtime_get = found<int (Time *, int)>("xtime_get");

extern "C" {

// The start of the runtime frees the names of types with it; none is asked for here.
void __cdecl __std_type_info_destroy_list(void *) {}

BOOL APIENTRY raven_library_entry(HMODULE module, DWORD reason, void *process_ends);
void raven_threads_detached(void) {}

}

namespace std {

__declspec(dllimport) const char *__cdecl _Syserror_map(int error);
__declspec(dllimport) const char *__cdecl _Winerror_map(int error);
__declspec(dllimport) const char *__cdecl _Future_error_map(int error);
__declspec(dllimport) unsigned int __cdecl _Random_device();

namespace tr2 { namespace sys {

enum file_type { status_unknown };
struct space_info {
	unsigned long long capacity, free, available;
};
// The room for a name was a plain pointer at first.
#if RAVEN_CXX_VERSION == 110
#define ROOM(type) type *
#else
#define ROOM(type) type (&)[260]
#endif
__declspec(dllimport) void *__cdecl _Open_dir(ROOM(wchar_t), const wchar_t *, int &, file_type &);
__declspec(dllimport) void *__cdecl _Open_dir(ROOM(char), const char *, int &, file_type &);
__declspec(dllimport) wchar_t *__cdecl _Read_dir(ROOM(wchar_t), void *, file_type &);
__declspec(dllimport) void __cdecl _Close_dir(void *);
__declspec(dllimport) wchar_t *__cdecl _Current_get(ROOM(wchar_t));
__declspec(dllimport) bool __cdecl _Current_set(const wchar_t *);
__declspec(dllimport) int __cdecl _Make_dir(const wchar_t *);
__declspec(dllimport) bool __cdecl _Remove_dir(const wchar_t *);
__declspec(dllimport) int __cdecl _Copy_file(const wchar_t *, const wchar_t *, bool);
__declspec(dllimport) int __cdecl _Rename(const wchar_t *, const wchar_t *);
__declspec(dllimport) int __cdecl _Link(const wchar_t *, const wchar_t *);
__declspec(dllimport) int __cdecl _Unlink(const wchar_t *);
__declspec(dllimport) file_type __cdecl _Stat(const wchar_t *, int &);
__declspec(dllimport) file_type __cdecl _Lstat(const wchar_t *, int &);
__declspec(dllimport) unsigned long long __cdecl _File_size(const wchar_t *);
__declspec(dllimport) space_info __cdecl _Statvfs(const wchar_t *);
__declspec(dllimport) int __cdecl _Equivalent(const wchar_t *, const wchar_t *);
__declspec(dllimport) long long __cdecl _Last_write_time(const wchar_t *);
__declspec(dllimport) void __cdecl _Last_write_time(const wchar_t *, long long);

} }

}

namespace {

const char *const expected[] = {
#if RAVEN_CXX_VERSION == 80
#include "cxx_2005_lines.inc"
#elif RAVEN_CXX_VERSION == 90
#include "cxx_2008_lines.inc"
#elif RAVEN_CXX_VERSION == 100
#include "cxx_2010_lines.inc"
#elif RAVEN_CXX_VERSION == 110
#include "cxx_2012_lines.inc"
#else
#include "cxx_2013_lines.inc"
#endif
	nullptr};
bool comparing;
unsigned lines, different;
HANDLE output;

void put(const char *format, ...)
{
	char text[1200];
	va_list arguments;
	va_start(arguments, format);
	const int size = _vsnprintf(text, sizeof(text) - 1, format, arguments);
	va_end(arguments);
	DWORD written;
	WriteFile(output, text, size < 0 ? sizeof(text) - 1 : size, &written, nullptr);
}

void say(const char *format, ...)
{
	char line[512];
	va_list arguments;
	va_start(arguments, format);
	const int size = _vsnprintf(line, sizeof(line) - 1, format, arguments);
	va_end(arguments);
	line[size < 0 ? sizeof(line) - 1 : size] = 0;
	// Lines are lines of C strings too, so that the list of expected ones can be made of them.
	for (char *at = line; *at; ++at)
		if (*at == '\n' || *at == '\r' || *at == '\\' || *at == '"')
			*at = '|';
	if (comparing) {
		const char *wanted = lines < _countof(expected) - 1 ? expected[lines] : "nothing";
		++lines;
		if (!strcmp(line, wanted))
			return;
		++different;
		put("FAIL line %u, not \"%s\": ", lines, wanted);
	}
	put("%s\r\n", line);
}

// The kind of the exception being handled, the closest one the standard names.
const char *kind()
{
	try {
		throw;
	} catch (const std::ios_base::failure &) {
		return "failure";
	} catch (const std::system_error &) {
		return "system_error";
	} catch (const std::length_error &) {
		return "length_error";
	} catch (const std::out_of_range &) {
		return "out_of_range";
	} catch (const std::logic_error &) {
		return "logic_error";
	} catch (const std::runtime_error &) {
		return "runtime_error";
	} catch (const std::bad_cast &) {
		return "bad_cast";
	} catch (...) {
		return "exception";
	}
}

template <class Function>
void attempt(const char *name, Function function)
{
	try {
		function();
		say("%s: done", name);
	} catch (const std::exception &error) {
		say("%s: %s \"%s\"", name, kind(), error.what());
	}
}

std::string narrow(const std::wstring &text)
{
	std::string result;
	for (const wchar_t unit : text) {
		char number[8];
		if (unit < 0x7f)
			result += static_cast<char>(unit);
		else {
			wsprintfA(number, "<%x>", unit);
			result += number;
		}
	}
	return result;
}

template <class Character, class Value>
std::basic_string<Character> written(Value value, std::ios_base::fmtflags flags, int precision, int width, Character fill)
{
	std::basic_ostringstream<Character> stream;
	stream.flags(flags);
	stream.precision(precision);
	stream.width(width);
	stream.fill(fill);
	stream << value;
	return stream.str();
}

void numbers_written()
{
	using std::ios_base;
	const ios_base::fmtflags styles[] = {{}, ios_base::fixed, ios_base::scientific, ios_base::fixed | ios_base::scientific,
		ios_base::showpoint | ios_base::showpos, ios_base::uppercase | ios_base::scientific, ios_base::internal | ios_base::showpos, ios_base::left};
	const double values[] = {0, -0.0, 1, -1.5, 3.14159265358979, 1e10, 1.5e-7, 123456789.125, 1e300, 2.5, 4.9e-324};
	int at = 0;
	for (const auto style : styles) {
		std::string line;
		for (const double value : values)
			line += written<char>(value, style, 6, 0, ' ') + ' ';
		say("written %d: %s", at++, line.c_str());
	}
	for (const int precision : {0, 1, 3, 17, 30})
		say("precision %d: %s %s %s", precision, written<char>(2.0 / 3, {}, precision, 0, ' ').c_str(),
			written<char>(2.0 / 3, ios_base::fixed, precision, 0, ' ').c_str(), written<char>(1234567.0 / 3, ios_base::scientific, precision, 0, ' ').c_str());
	say("wide: %s", narrow(written<wchar_t>(-12.5, ios_base::internal, 3, 12, L'*')).c_str());
	const double endless = std::numeric_limits<double>::infinity(), none = std::numeric_limits<double>::quiet_NaN();
	say("endless: %s %s %s", written<char>(endless, {}, 6, 0, ' ').c_str(), written<char>(-endless, ios_base::uppercase, 3, 12, '*').c_str(),
		written<char>(none, ios_base::fixed, 6, 0, ' ').c_str());
	say("float: %s long double: %s", written<char>(0.1f, {}, 12, 0, ' ').c_str(), written<char>(0.1L, {}, 20, 0, ' ').c_str());
	for (const auto base : {ios_base::dec, ios_base::hex, ios_base::oct})
		say("whole: %s %s %s %s", written<char>(-255, base, 6, 0, ' ').c_str(), written<char>(255u, base | ios_base::showbase, 6, 8, '0').c_str(),
			written<char>(1234567890123LL, base | ios_base::uppercase | ios_base::showbase, 6, 20, '.').c_str(),
			written<char>(0, base | ios_base::showbase | ios_base::showpos, 6, 0, ' ').c_str());
	say("truth: %s %s", written<char>(true, {}, 6, 0, ' ').c_str(), written<char>(false, ios_base::boolalpha, 6, 8, '-').c_str());
	say("short: %s", written<char>(static_cast<short>(-1), ios_base::hex, 6, 0, ' ').c_str());
}

template <class Value>
void read_as(const char *name, const char *text, std::ios_base::fmtflags flags)
{
	std::istringstream stream(text);
	stream.flags(flags | std::ios_base::skipws);
	Value value = 77;
	stream >> value;
	const int state = stream.rdstate();
	stream.clear();
	std::string rest;
	std::getline(stream, rest);
	std::ostringstream shown;
	shown << std::setprecision(17) << value;
	say("read %s \"%s\": %s state %d rest \"%s\"", name, text, shown.str().c_str(), state, rest.c_str());
}

void numbers_read()
{
	using std::ios_base;
	for (const char *text : {"12", " -7x", "0x1f", "077", "+5", "99999999999", "-99999999999", "", "x", "1,234", "-", "0x", "08"}) {
		read_as<int>("int", text, ios_base::dec);
		read_as<int>("int of any base", text, {});
		read_as<unsigned>("unsigned", text, ios_base::hex);
		read_as<long long>("long long", text, ios_base::dec);
	}
	for (const char *text : {"40000", "-40000", "32767"})
		read_as<short>("short", text, ios_base::dec);
	for (const char *text : {"1.5", "-2e3", "1e", "1e+", ".5", "5.", "1e400", "-1e400", "1e-400", "0x1.8p3", "inf", "nan", "1.5.5", "12345678901234567890", "1e5000",
			 "0.1000000000000000055511151231257827021181583404541015625", "4.9e-324", "."}) {
		read_as<double>("double", text, ios_base::dec);
		read_as<float>("float", text, ios_base::dec);
	}
	std::istringstream truth("true false 1 2 tru");
	bool value;
	std::string seen;
	truth >> std::boolalpha >> value;
	seen += value ? 'T' : 'F';
	truth >> value;
	seen += value ? 'T' : 'F';
	truth >> std::noboolalpha >> value;
	seen += value ? 'T' : 'F';
	truth >> value;
	say("truth read: %s%c state %d", seen.c_str(), value ? 'T' : 'F', truth.rdstate());
	void *address = nullptr;
	std::istringstream pointer("1234abcd");
	pointer >> address;
	say("pointer read: %x", static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(address)));
}

void conversions()
{
	char *end;
	int error;
	for (const char *text : {"1.25", "  7e2z", "", "1e999", "-1e-999", "0x10", "+.5e-3", "infinity"}) {
		error = 0;
		const double value = Stodx(text, &end, 0, &error);
		say("to a number \"%s\": %.17g left %d error %d", text, value, static_cast<int>(strlen(end)), error);
		error = 0;
		const float smaller = Stofx(text, &end, 1, &error);
		say("to a float, times ten: %.9g left %d error %d", smaller, static_cast<int>(strlen(end)), error);
	}
	for (const char *text : {"42", "-42", "0x1F", "017", "99999999999999999999", "-99999999999999999999", "2147483648", "-2147483649", "zz", "", "  9 "})
		for (const int base : {0, 10, 16, 36, 1}) {
			int errors[4] = {};
			char *ends[4];
			const long first = Stolx(text, &ends[0], base, &errors[0]);
			const unsigned long second = Stoulx(text, &ends[1], base, &errors[1]);
			const long long third = RAVEN_CXX_VERSION > 80 ? Stollx(text, &ends[2], base, &errors[2]) : first;
			const unsigned long long fourth = RAVEN_CXX_VERSION > 80 ? Stoullx(text, &ends[3], base, &errors[3]) : Stoulx(text, &ends[3], base, &errors[3]);
			say("whole \"%s\" base %d: %ld %d, %lu %d, %I64d %d, %I64u %d left %d %d", text, base, first, errors[0], second, errors[1], third, errors[2],
				fourth, errors[3], static_cast<int>(strlen(ends[0])), static_cast<int>(strlen(ends[3])));
		}
	for (double value : {0.0, 1.0, -3.75, 1e-310, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
		double scaled = value, part = value;
		short power = 99;
		const short kind = Dtest(&value), scale_kind = Dscale(&scaled, 5), part_kind = RAVEN_CXX_VERSION > 100 ? Dunscale(&power, &part) : 0;
		say("parts of %.6g: kind %d scaled %d %.6g part %d %.6g %d", value, kind, scale_kind, scaled, part_kind, part, power);
	}
	for (const double value : {0.0, 0.5, -2.0, 30.0, 720.0}) {
		double grown = value;
		const short kind = Exp(&grown, 2, 0);
		say("powers of %g: %d %.12g %.12g %.12g", value, kind, grown, Cosh(value, 1), Sinh(value, 1));
	}
	const double terms[] = {2, -3, 4};
	say("polynomial: %.17g", Poly(1.5, terms, 2));
#if RAVEN_CXX_VERSION > 100
	double precise[4], space[16], third[4];
	Xp_setw(precise, 4, 3);
	Xp_invx(precise, 4, space);
	say("a third: %.17g %.17g", Xp_getw(precise, 4), precise[0]);
	Xp_setw(third, 4, 3);
	Xp_mulx(precise, 4, third, 4, space);
	Xp_setw(third, 4, 1);
	Xp_subx(precise, 4, third, 4);
	say("three thirds less one: %d", Xp_getw(precise, 4) > -1e-30 && Xp_getw(precise, 4) < 1e-30);
	Xp_setw(precise, 4, 2);
	Xp_sqrtx(precise, 4, space);
	say("root of two: %.17g", Xp_getw(precise, 4));
#endif
}

void streams()
{
	std::istringstream words("  one two\n three   ");
	std::string word;
	words >> std::ws;
	say("after blanks: %c", words.peek());
	while (words >> word)
		say("word: %s", word.c_str());
	say("words end: %d", words.rdstate());
	std::istringstream text("line one\nline two\r\n\nlast");
	char part[8];
	text.getline(part, sizeof(part));
	say("part: %s state %d count %d", part, text.rdstate(), static_cast<int>(text.gcount()));
	text.clear();
	text.getline(part, sizeof(part));
	say("part: %s state %d count %d", part, text.rdstate(), static_cast<int>(text.gcount()));
	text.ignore(6);
	say("ignored: %d at %d", static_cast<int>(text.gcount()), static_cast<int>(text.tellg()));
	text.unget();
	text.putback('e');
	say("put back: %d %c", text.rdstate(), text.peek());
	text.seekg(-4, std::ios_base::end);
	text.read(part, 7);
	part[text.gcount()] = 0;
	say("read: %s %d state %d", part, static_cast<int>(text.gcount()), text.rdstate());
	attempt("a stream that throws", [&] { text.exceptions(std::ios_base::eofbit); });
	attempt("a stream without a buffer that throws", [] {
		std::ostream none(nullptr);
		say("no buffer: %d", none.rdstate());
		none.exceptions(std::ios_base::badbit);
	});
	std::ostringstream out;
	out << "a" << std::setw(5) << "b" << std::left << std::setw(4) << 'c' << std::setfill('.') << std::setw(6) << 12 << std::endl << std::ends;
	say("put: %s size %d", out.str().c_str(), static_cast<int>(out.str().size()));
	out.seekp(1);
	out << "XY";
	say("put over: %s", out.str().substr(0, 5).c_str());
	std::ios copy(nullptr);
	copy.copyfmt(out);
	say("copied: %c %d", copy.fill(), static_cast<int>(copy.flags()));
	const int place = std::ios_base::xalloc() - std::ios_base::xalloc();
	out.iword(3) = 5;
	say("own words: %d %ld %d", place, out.iword(3), out.pword(4) == nullptr);
	std::cout.clear();
	say("standard: %d %d %d", std::cout.good(), std::cin.tie() == &std::cout, std::cerr.tie() == &std::cout);
}

void facets()
{
	const std::locale plain = std::locale::classic();
	say("plain: %s same %d", plain.name().c_str(), plain == std::locale("C"));
	attempt("unknown", [] { std::locale("no such place"); });
	for (const char *name : {"en-US", "German_Germany.1252", "it-IT"}) {
		std::locale there;
		attempt(name, [&] { there = std::locale(name); });
		say("name: %s", there.name().c_str());
		const auto &marks = std::use_facet<std::numpunct<char>>(there);
		const std::string groups = marks.grouping();
		say("marks: %d %d groups %d %s %s", static_cast<BYTE>(marks.decimal_point()), static_cast<BYTE>(marks.thousands_sep()), groups.empty() ? -1 : groups[0],
			marks.truename().c_str(), marks.falsename().c_str());
		std::ostringstream stream;
		stream.imbue(there);
		stream << 1234567 << ' ' << 1234567.5 << ' ' << std::fixed << std::setprecision(2) << 1234567.891 << ' ' << std::hex << 0xfffff;
		say("numbers: %s", stream.str().c_str());
		std::istringstream back("1.234.567 1,234,567");
		back.imbue(there);
		long first = 0, second = 0;
		back >> first;
		const int state = back.rdstate();
		back.clear();
		back.ignore(100, ' ');
		back >> second;
		say("numbers read: %ld %d %ld %d", first, state, second, back.rdstate());
		const auto &money = std::use_facet<std::moneypunct<wchar_t, false>>(there);
		say("money: %x %x %s %s digits %d", money.decimal_point(), money.thousands_sep(), narrow(money.curr_symbol()).c_str(), narrow(money.negative_sign()).c_str(),
			money.frac_digits());
		const auto form = money.neg_format();
		say("money form: %d %d %d %d", form.field[0], form.field[1], form.field[2], form.field[3]);
		std::wostringstream paid;
		paid.imbue(there);
		paid << std::showbase << std::put_money(L"-123456");
		say("paid: %s", narrow(paid.str()).c_str());
		tm day = {};
		day.tm_year = 113;
		day.tm_mon = 9;
		day.tm_mday = 17;
		day.tm_hour = 15;
		day.tm_min = 4;
		day.tm_sec = 5;
		day.tm_wday = 4;
		day.tm_yday = 289;
		std::ostringstream when;
		when.imbue(there);
		when << std::put_time(&day, "%A %B %d %H:%M:%S %Y %j %p|%x|%X|%c");
		say("day: %s", when.str().c_str());
		std::istringstream times("Oktober 10/17/2013 15:04:05");
		times.imbue(there);
		tm read = {};
		const auto &reader = std::use_facet<std::time_get<char>>(there);
		std::ios_base::iostate error = std::ios_base::goodbit;
		reader.get_monthname(std::istreambuf_iterator<char>(times), {}, times, error, &read);
		say("month read: %d state %d order %d", read.tm_mon, error, reader.date_order());
		const auto &order = std::use_facet<std::collate<char>>(there);
		const char a[] = "apple", b[] = "Banana", c[] = "\xe4pfel";
		say("order: %d %d %d hash %d", order.compare(a, a + 5, b, b + 6), order.compare(c, c + 5, a, a + 5), order.compare(b, b + 6, c, c + 5),
			order.hash(a, a + 5) == order.hash(b, b + 6));
		const auto &letters = std::use_facet<std::ctype<char>>(there);
		say("letters: %x %x alpha %d digit %d", static_cast<BYTE>(letters.toupper('\xe4')), static_cast<BYTE>(letters.tolower('\xc4')),
			letters.is(std::ctype_base::alpha, '\xe4'), letters.is(std::ctype_base::digit, '\xe4'));
		const auto &wide = std::use_facet<std::ctype<wchar_t>>(there);
		say("wide letters: %x %x alpha %d narrow %x widened %x", wide.toupper(0xe4), wide.tolower(0xc4), wide.is(std::ctype_base::alpha, 0xe4),
			static_cast<BYTE>(wide.narrow(0x20ac, '?')), wide.widen('\x80'));
		const auto &coding = std::use_facet<std::codecvt<wchar_t, char, raven_state>>(there);
		raven_state state_of{};
		const char bytes[] = "a\x80\xe4";
		const char *next;
		wchar_t units[4] = {}, *end;
		const int result = coding.in(state_of, bytes, bytes + 3, next, units, units + 4, end);
		say("decoded: %d %d %x %x %x max %d always %d", result, static_cast<int>(end - units), units[0], units[1], units[2], coding.max_length(),
			coding.always_noconv());
	}
	// The runtimes up to 2010 do not know the short names yet.
	const char *const german = RAVEN_CXX_VERSION <= 100 ? "German_Germany.1252" : "de-DE";
	const std::locale mixed(plain, std::locale(german), std::locale::numeric);
	say("mixed: %s", mixed.name().c_str());
	attempt("no facet", [&] {
		struct Own : std::locale::facet {
			static std::locale::id &number()
			{
				static std::locale::id id;
				return id;
			}
		};
	#if RAVEN_CXX_VERSION > 90
	if (!std::use_facet<std::ctype<char>>(mixed).table())
			throw std::runtime_error("no table");
#endif
	});
	const std::locale before = std::locale::global(std::locale(german));
	say("global: %s now %s", before.name().c_str(), std::locale().name().c_str());
	std::locale::global(before);
}

std::wstring folder;

void files()
{
	const std::wstring name = folder + L"\\text.txt";
	{
		std::ofstream file(name);
		say("file: open %d state %d", file.is_open(), file.rdstate());
		file << "first line\nsecond " << 42 << '\n';
		say("file: at %d", static_cast<int>(file.tellp()));
	}
	std::ifstream missing(folder + L"\\missing.txt");
	say("missing: open %d state %d", missing.is_open(), missing.rdstate());
	std::fstream both(name, std::ios_base::in | std::ios_base::out | std::ios_base::binary);
	std::string line;
	std::getline(both, line);
	say("line: %s at %d ends with %d", line.substr(0, 10).c_str(), static_cast<int>(both.tellg()), line.back());
	both.seekp(0, std::ios_base::end);
	both << "third";
	both.seekg(-7, std::ios_base::cur);
	std::getline(both, line);
	std::getline(both, line);
	say("line: %s state %d", line.c_str(), both.rdstate());
	both.close();
	say("closed: %d", both.rdstate());
	both.close();
	say("closed again: %d", both.rdstate());
	std::ofstream more(name, std::ios_base::app);
	more << "!";
	more.close();
	std::ifstream whole(name);
	std::ostringstream all;
	all << whole.rdbuf();
	say("whole: %s size %d", all.str().c_str(), static_cast<int>(all.str().size()));
	whole.close();
	std::ofstream only(name, std::ios_base::out | std::ios_base::_Noreplace);
	say("not replaced: %d", only.is_open());
	std::wofstream wide(name);
	wide << L"\x00e9" << 1.5;
	say("wide: %d", wide.rdstate());
	wide << L"\x4e00";
	wide.flush();
	say("wide, not in the code page: %d", wide.rdstate());
	wide.close();
	std::filebuf buffer;
	say("buffer: %d %d", buffer.open(name, std::ios_base::in | std::ios_base::binary) == &buffer, buffer.open(name, std::ios_base::in) == nullptr);
	say("buffer: %x available %d", buffer.sgetc(), buffer.in_avail() > 0);
	std::filebuf moved(std::move(buffer));
	say("moved: %d %d %x", buffer.is_open(), moved.is_open(), moved.sbumpc());
}

void directories()
{
	using namespace std::tr2::sys;
	const std::wstring inner = folder + L"\\inner", one = inner + L"\\one", two = inner + L"\\two", three = inner + L"\\three";
	const int made = _Make_dir(inner.c_str()), again = _Make_dir(inner.c_str()), deep = _Make_dir((folder + L"\\a\\b").c_str());
	say("directory: %d again %d without a parent %d", made, again, deep);
	{
		std::ofstream file(one);
		file << "12345";
	}
	int copied = _Copy_file(one.c_str(), two.c_str(), true);
	say("copy: %d", copied);
	copied = _Copy_file(one.c_str(), two.c_str(), true);
	say("copy again: %d %d", copied, _Copy_file(one.c_str(), two.c_str(), false));
	say("rename: %d", _Rename(two.c_str(), three.c_str()));
	say("rename nothing: %d", _Rename(two.c_str(), three.c_str()));
	say("link: %d", _Link(one.c_str(), two.c_str()));
	say("same: %d %d %d", _Equivalent(one.c_str(), two.c_str()), _Equivalent(one.c_str(), three.c_str()), _Equivalent(one.c_str(), L"nowhere"));
	say("size: %I64d nothing %I64d", _File_size(one.c_str()), _File_size(L"nowhere"));
	for (const wchar_t *path : {one.c_str(), inner.c_str(), L"nowhere", L"", L"nowhere\\at\\all"}) {
		int error = 77, link_error = 77;
		const int kind = _Stat(path, error), link_kind = _Lstat(path, link_error);
		say("kind: %d %d, %d %d", kind, error, link_kind, link_error);
	}
	wchar_t found[260] = L"?";
	int error = 77;
	file_type kind = file_type(99);
	std::vector<std::string> names;
	void *listing = _Open_dir(found, inner.c_str(), error, kind);
	say("listing: %d error %d", listing != nullptr, error);
	while (listing && *found) {
		names.push_back(narrow(found) + " " + std::to_string(static_cast<int>(kind)));
		_Read_dir(found, listing, kind);
	}
	if (listing)
		_Close_dir(listing);
	std::sort(names.begin(), names.end());
	for (const auto &each : names)
		say("listed: %s", each.c_str());
	error = 77;
	kind = file_type(99);
	listing = _Open_dir(found, L"nowhere", error, kind);
	say("no listing: %d error %d kind %d name %d", listing != nullptr, error, kind, *found);
	const auto stamp = [&one] {
		const HANDLE file = CreateFileW(one.c_str(), 0, 7, nullptr, OPEN_EXISTING, 0, nullptr);
		ULARGE_INTEGER ticks = {};
		FILETIME time = {};
		GetFileTime(file, nullptr, nullptr, &time);
		CloseHandle(file);
		ticks.LowPart = time.dwLowDateTime;
		ticks.HighPart = time.dwHighDateTime;
		return ticks.QuadPart;
	};
	const auto fresh = stamp();
	for (const long long time : {0LL, 1LL, 1000000000LL, 1000000001LL, 10000000000LL, 130000000000000000LL, 13000000000LL, -1LL}) {
		SetLastError(0);
		_Last_write_time(one.c_str(), time);
		const DWORD failure = GetLastError();
		const auto now = stamp();
		say("written %I64d: %I64d kept %d ticks %I64u error %u", time, now == fresh ? 0 : _Last_write_time(one.c_str()), now == fresh, now == fresh ? 0 : now, failure);
	}
	say("no write time: %I64d", _Last_write_time(L"nowhere"));
	const space_info room = _Statvfs(folder.c_str()), none = _Statvfs(L"Q:\\nowhere");
	say("room: %d %d nothing %I64u %I64u %I64u", room.capacity > room.free, room.available <= room.free, none.capacity, none.free, none.available);
	wchar_t before[260];
	_Current_get(before);
	const bool went = _Current_set(inner.c_str()), lost = _Current_set(L"nowhere");
	_Current_get(found);
	say("current: %d %d %d", went, lost, !lstrcmpiW(found, inner.c_str()));
	_Current_set(before);
	say("not empty: %d", _Remove_dir(inner.c_str()));
	for (const auto &path : {one, two, three})
		_Unlink(path.c_str());
	say("removed: %d nothing %d %d", _Remove_dir(inner.c_str()), _Remove_dir(inner.c_str()), _Unlink(one.c_str()));
}

void errors()
{
	for (int code = -1; code < 145; ++code)
		if (code < 45 || code > 99)
			say("error %d: %s", code, std::_Syserror_map(code));
	for (int code = -1; code < 20000; ++code)
		if (const char *text = std::_Winerror_map(code))
			say("windows error %d: %s", code, text);
	for (int code = 0; code < 7; ++code) {
		const char *text = std::_Future_error_map(code);
		say("future error %d: %s", code, text ? text : "none");
	}
	attempt("too long", [] { std::string("ab").append(std::string::npos, 'x'); });
	attempt("too far", [] { std::string("ab").substr(3); });
	attempt("vector", [] { std::vector<int>(3).at(3); });
}

int counted;

void __cdecl count_once()
{
	++counted;
}

struct Shared {
	Handle mutex, condition;
	int slot, turn, ended;
};

void __cdecl slot_ends(void *value)
{
	++*static_cast<int *>(value);
}

int __cdecl work(void *argument)
{
	Shared &shared = *static_cast<Shared *>(argument);
	Tss_set(shared.slot, &shared.ended);
	Mtx_lock(&shared.mutex);
	shared.turn = 1;
	Cnd_broadcast(&shared.condition);
	while (shared.turn != 2)
		Cnd_wait(&shared.condition, &shared.mutex);
	Mtx_unlock(&shared.mutex);
	return 42;
}

Time later(int milliseconds)
{
	Time time;
	xtime_get(&time, 1);
	time.nanoseconds += milliseconds * 1000000;
	time.seconds += time.nanoseconds / 1000000000;
	time.nanoseconds %= 1000000000;
	return time;
}

void threads()
{
	for (const int kind : {1, 2, 4, 0x101, 0x102, 0x104}) {
		Handle mutex = nullptr;
		const int made = Mtx_init(&mutex, kind), locked = Mtx_lock(&mutex), again = kind == 1 || kind == 4 ? -1 : Mtx_trylock(&mutex);
		const int owns = Mtx_current_owns(&mutex);
		if (!again)
			Mtx_unlock(&mutex);
		say("mutex %x: %d %d again %d owns %d unlocked %d owns %d", kind, made, locked, again, owns, Mtx_unlock(&mutex), Mtx_current_owns(&mutex));
		Mtx_destroy(&mutex);
	}
	Shared shared = {};
	Mtx_init(&shared.mutex, 4);
	Cnd_init(&shared.condition);
	const int slot = Tss_create(&shared.slot, slot_ends);
	say("slot: %d empty %d", slot, Tss_get(shared.slot) == nullptr);
	ThreadId thread = {};
	Mtx_lock(&shared.mutex);
	const int made = Thrd_create(&thread, work, &shared);
	while (shared.turn != 1)
		Cnd_wait(&shared.condition, &shared.mutex);
	Time until = later(20);
	const int late = Cnd_timedwait(&shared.condition, &shared.mutex, &until);
	shared.turn = 2;
	Cnd_signal(&shared.condition);
	Mtx_unlock(&shared.mutex);
	int result = 0;
	const int same = Thrd_equal(thread, Thrd_current()), joined = Thrd_join(thread, &result);
	say("thread: %d same %d joined %d result %d waited %d slots ended %d", made, same, joined, result, late, shared.ended);
	Tss_delete(shared.slot);
	Cnd_destroy(&shared.condition);
	Mtx_destroy(&shared.mutex);
	int once = 0;
	Call_once(&once, count_once);
	Call_once(&once, count_once);
	say("once: %d", counted);
}

// What the library of 2012 had and the next one did not.
#if RAVEN_CXX_VERSION == 110
void only_2012()
{
	const auto kind = found<unsigned short (const char *)>("wctype");
	for (const char *const name : {"alnum", "alpha", "blank", "cntrl", "digit", "graph", "lower", "print", "punct", "space", "upper", "xdigit", "none"})
		say("kind %s: %x", name, kind(name));
	const auto way = found<unsigned short (const char *)>("wctrans");
	const auto change = found<wint_t (wint_t, unsigned short)>("towctrans");
	for (const char *const name : {"tolower", "toupper", "none"})
		say("way %s: %x", name, way(name));
	for (unsigned short number = 0; number < 4; ++number)
		say("way %u: %x %x", number, change(L'a', number), change(L'A', number));
	const auto text = found<const char *(int)>(sizeof(void *) == 8 ? "?_Get_future_error_what@std@@YAPEBDH@Z" : "?_Get_future_error_what@std@@YAPBDH@Z");
	for (int error = -1; error < 4; ++error) {
		const char *const what = text(error);
		say("future %d: %s", error, what ? what : "none");
	}
	using Pointer = const void *(__thiscall *)(const std::ios_base *);
	const auto pointer = reinterpret_cast<Pointer>(found<void()>(sizeof(void *) == 8 ? "??Bios_base@std@@QEBAPEAXXZ" : "??Bios_base@std@@QBEPAXXZ"));
	std::ostringstream stream;
	const std::ios_base *const base = &stream;
	say("pointer: %d", pointer(base) == base);
	stream.setstate(std::ios_base::eofbit);
	say("pointer at the end: %d", pointer(base) == base);
	stream.setstate(std::ios_base::failbit);
	say("pointer after a failure: %d", pointer(base) == nullptr);
	stream.clear();
	using Manipulator = std::ostream &(__cdecl *)(std::ostream &);
	for (const char *const name : {"endl", "ends", "flush"}) {
		char full[120];
		wsprintfA(full, sizeof(void *) == 8 ? "?%s@std@@YAAEAV?$basic_ostream@DU?$char_traits@D@std@@@1@AEAV21@@Z" :
			"?%s@std@@YAAAV?$basic_ostream@DU?$char_traits@D@std@@@1@AAV21@@Z", name);
		reinterpret_cast<Manipulator>(found<void()>(full))(stream);
		say("%s: %u", name, static_cast<unsigned>(stream.str().size()));
	}
	const auto cancelled = found<bool()>("?is_task_cancellation_requested@Concurrency@@YA_NXZ");
	say("cancelled: %d", cancelled());
	try {
		found<void()>("?cancel_current_task@Concurrency@@YAXXZ")();
	} catch (const std::exception &error) {
		say("cancelling: %s", error.what());
	}
	const auto next = found<unsigned()>("?_GetNextAsyncId@details@Concurrency@@YAIXZ");
	const unsigned first = next();
	say("numbers: %u", next() - first);
	say("thread: %d", found<unsigned long()>("?_GetCurrentThreadId@details@Concurrency@@YAKXZ")() == GetCurrentThreadId());
}
#endif

// What the library of 2010 had and the next one did not, and what tells its classes from those after it.
#if RAVEN_CXX_VERSION == 100
#define NAME(wide, narrow) (sizeof(void *) == 8 ? wide : narrow)

template <class Number>
void limits_of(const char *letter)
{
	const auto function = [&](const char *name) {
		char full[120];
		wsprintfA(full, "?%s@?$numeric_limits@%s@std@@SA%sXZ", name, letter, letter);
		return found<Number ()>(full);
	};
	const auto value = [&](const char *name) {
		char full[120];
		wsprintfA(full, "?%s@?$numeric_limits@%s@std@@2HB", name, letter);
		const auto there = reinterpret_cast<const int *>(found<void()>(full));
		return there ? *there : -1;
	};
	say("limits of %s: digits %d %d %d", letter, value("digits"), value("digits10"), value("max_digits10"));
	for (const char *const name : {"min", "max", "lowest", "epsilon", "round_error", "denorm_min", "infinity", "quiet_NaN", "signaling_NaN"}) {
		Number number = function(name)();
		unsigned long long bits = 0;
		memcpy(&bits, &number, sizeof(number));
		// The way a number that signals is returned on x86 makes it quiet.
		if (Number(0.5) != Number(0) && !strcmp(name, "signaling_NaN"))
			bits = number != number;
		say(" %s %I64x", name, bits);
	}
}

template <class... Arguments>
void size_of(const char *name, const char *constructor, Arguments... arguments)
{
	alignas(16) unsigned char room[1024];
	memset(room, 0xcc, sizeof(room));
	const auto make = reinterpret_cast<void *(__thiscall *)(void *, Arguments...)>(found<void()>(constructor));
	if (!make) {
		say("size of %s: none", name);
		return;
	}
	make(room, arguments...);
	size_t size = sizeof(room);
	while (size && room[size - 1] == 0xcc)
		--size;
	say("size of %s: %u", name, static_cast<unsigned>((size + sizeof(void *) - 1) / sizeof(void *)));
}

void place_of(const char *table, const char *function)
{
	const auto entries = reinterpret_cast<void *const *>(found<void()>(table));
	const auto wanted = reinterpret_cast<void *>(found<void()>(function));
	int index = 0;
	while (entries && index < 20 && entries[index] != wanted)
		++index;
	say("%.40s: %d", function, wanted ? index : -1);
}

void category(const char *name)
{
	char full[80];
	wsprintfA(full, NAME("?%s_category@std@@YAAEBVerror_category@1@XZ", "?%s_category@std@@YAABVerror_category@1@XZ"), name);
	const std::error_category &category = found<const std::error_category &()>(full)();
	say("category %s", category.name());
	// The library's strings were longer by a word.
	alignas(std::string) char room[sizeof(std::string) + 16];
	for (const int code : {-1, 0, 1, 2, 5, 13, 22, 42, 100, 101, 110, 140, 145, 10004, 10061, 20000}) {
		const auto text = new (room) std::string(category.message(code));
		const auto condition = category.default_error_condition(code);
		say(" %d %s: %d %d", code, text->c_str(), condition.value(), &condition.category() == &category);
		text->~basic_string();
	}
}

void only_2010()
{
	limits_of<bool>("_N");
	limits_of<char>("D");
	limits_of<signed char>("C");
	limits_of<unsigned char>("E");
	limits_of<short>("F");
	limits_of<unsigned short>("G");
	limits_of<wchar_t>("_W");
	limits_of<int>("H");
	limits_of<unsigned>("I");
	limits_of<long>("J");
	limits_of<unsigned long>("K");
	limits_of<__int64>("_J");
	limits_of<unsigned __int64>("_K");
	limits_of<float>("M");
	limits_of<double>("N");
	limits_of<long double>("O");
	size_of("streambuf", NAME("??0?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAA@XZ", "??0?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAE@XZ"));
	size_of<size_t>("codecvt", NAME("??0?$codecvt@_WDH@std@@QEAA@_K@Z", "??0?$codecvt@_WDH@std@@QAE@I@Z"), 1);
	size_of<size_t>("wide ctype", NAME("??0?$ctype@_W@std@@QEAA@_K@Z", "??0?$ctype@_W@std@@QAE@I@Z"), 1);
	size_of<const short *, bool, size_t>("narrow ctype", NAME("??0?$ctype@D@std@@QEAA@PEBF_N_K@Z", "??0?$ctype@D@std@@QAE@PBF_NI@Z"), nullptr, false, 1);
	size_of<const char *>("locale information", NAME("??0_Locinfo@std@@QEAA@PEBD@Z", "??0_Locinfo@std@@QAE@PBD@Z"), "C");
	place_of("??_7?$basic_streambuf@DU?$char_traits@D@std@@@std@@6B@", NAME("?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ",
		"?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ"));
	place_of("??_7?$codecvt@_WDH@std@@6B@", NAME("?do_out@?$codecvt@_WDH@std@@MEBAHAEAHPEB_W1AEAPEB_WPEAD3AEAPEAD@Z",
		"?do_out@?$codecvt@_WDH@std@@MBEHAAHPB_W1AAPB_WPAD3AAPAD@Z"));
	place_of("??_7?$codecvt@_WDH@std@@6B@", NAME("?do_length@?$codecvt@_WDH@std@@MEBAHAEBHPEBD1_K@Z", "?do_length@?$codecvt@_WDH@std@@MBEHABHPBD1I@Z"));
	place_of("??_7?$ctype@_W@std@@6B@", NAME("?do_is@?$ctype@_W@std@@MEBA_NF_W@Z", "?do_is@?$ctype@_W@std@@MBE_NF_W@Z"));
	place_of("??_7?$ctype@D@std@@6B@", NAME("?do_tolower@?$ctype@D@std@@MEBADD@Z", "?do_tolower@?$ctype@D@std@@MBEDD@Z"));
	for (const char *const name : {"generic", "iostream", "system"})
		category(name);
	attempt("function", [] { found<void()>("?_Xfunc@tr1@std@@YAXXZ")(); });
	attempt("memory", [] { found<void()>("?_Xmem@tr1@std@@YAXXZ")(); });
	attempt("no memory", [] { found<void()>("?_Nomemory@std@@YAXXZ")(); });
	attempt("expression", [] { found<void(int)>("?_Xbad@tr1@std@@YAXW4error_type@regex_constants@12@@Z")(3); });
	struct Page {
		unsigned long locale;
		unsigned page;
	};
	const auto pages = found<Page()>("_Getcvt"), order = found<Page()>("_Getcoll");
	for (const char *const name : {"C", "English_United States.1252", "Japanese_Japan.932"}) {
		const char *const set = setlocale(LC_ALL, name);
		const Page characters = pages(), sorted = order();
		say("locale %s: %lx %u %lx %u", set ? set : "none", characters.locale, characters.page, sorted.locale, sorted.page);
	}
	{
		// A length is told without touching the state it starts from.
		const std::locale japanese("Japanese_Japan.932");
		const auto &facet = std::use_facet<std::codecvt<wchar_t, char, raven_state>>(japanese);
		raven_state state{};
		const char text[] = "a\x82\xa0" "b\x82";
		for (const size_t most : {0, 1, 2, 3, 9}) {
			const int bytes = facet.length(state, text, text + 5, most);
			say("length of %u: %d state %d", static_cast<unsigned>(most), bytes, *reinterpret_cast<const int *>(&state));
			state = raven_state{};
		}
	}
	setlocale(LC_ALL, "C");
	const auto made = found<_locale_t(unsigned)>("_GetLocaleForCP")(1252);
	say("locale of a code page: %d", made != nullptr);
	unsigned long long left[2] = {0xffffffffffffffff, 1};
	found<void(unsigned long long *, unsigned long long)>(NAME("?_MP_Add@tr1@std@@YAXQEA_K_K@Z", "?_MP_Add@tr1@std@@YAXQA_K_K@Z"))(left, 2);
	say("sum: %I64x %I64x", left[0], left[1]);
	say("gamma: %.10f", found<double(double)>("?_XLgamma@tr1@std@@YANN@Z")(4.5));
}
#endif

#if RAVEN_CXX_VERSION <= 90
// What every call does with a stream that already stands in one of the eight states.
void states()
{
	for (int state = 0; state < 8; ++state) {
		const auto from = static_cast<std::ios_base::iostate>(state);
		const auto read = [&](const char *what, auto &&call) {
			std::istringstream text("abcdefghij");
			text.ignore(4);
			text.clear(from);
			const int answer = static_cast<int>(call(text));
			const int after = text.rdstate(), count = static_cast<int>(text.gcount());
			text.clear();
			const int place = static_cast<int>(text.rdbuf()->pubseekoff(0, std::ios_base::cur, std::ios_base::in));
			say("%s from %d: %d state %d count %d at %d", what, state, answer, after, count, place);
		};
		char room[8] = {};
		read("seekg by", [](auto &text) { return text.seekg(-2, std::ios_base::end).fail(); });
		read("seekg to", [](auto &text) { return text.seekg(1).fail(); });
		read("seekg out", [](auto &text) { return text.seekg(100).fail(); });
		read("tellg", [](auto &text) { return text.tellg(); });
		read("unget", [](auto &text) { return text.unget().fail(); });
		read("putback", [](auto &text) { return text.putback('d').fail(); });
		read("wrong putback", [](auto &text) { return text.putback('x').fail(); });
		read("peek", [](auto &text) { return text.peek(); });
		read("get", [](auto &text) { return text.get(); });
		read("sync", [](auto &text) { return text.sync(); });
		read("read", [&](auto &text) { return text.read(room, 3).fail(); });
		read("read all", [&](auto &text) { return text.read(room, 7).fail(); });
		read("readsome", [&](auto &text) { return text.readsome(room, 3); });
		read("getline", [&](auto &text) { return text.getline(room, 8).fail(); });
		read("get many", [&](auto &text) { return text.get(room, 4).fail(); });
		read("ignore", [](auto &text) { return text.ignore(2).fail(); });
		read("ignore to", [](auto &text) { return text.ignore(9, 'g').fail(); });
		read("ws", [](auto &text) { return std::ws(text).fail(); });
		read("word", [](auto &text) { std::string word; return (text >> word).fail(); });
		const auto write = [&](const char *what, auto &&call) {
			std::ostringstream text;
			text << "abcd";
			text.clear(from);
			const int answer = static_cast<int>(call(text)), after = text.rdstate();
			text.clear();
			say("%s from %d: %d state %d text %s at %d", what, state, answer, after, text.str().c_str(), static_cast<int>(text.tellp()));
		};
		write("seekp by", [](auto &text) { return text.seekp(-2, std::ios_base::end).fail(); });
		write("seekp to", [](auto &text) { return text.seekp(1).fail(); });
		write("tellp", [](auto &text) { return text.tellp(); });
		write("put", [](auto &text) { return text.put('x').fail(); });
		write("write", [](auto &text) { return text.write("xy", 2).fail(); });
		write("flush", [](auto &text) { return text.flush().fail(); });
		write("number", [](auto &text) { return (text << 12).fail(); });
	}
}
#endif

}

extern "C" void cxx_2013_entry()
{
	raven_library_entry(nullptr, DLL_PROCESS_ATTACH, nullptr);
	output = GetStdHandle(STD_OUTPUT_HANDLE);
	const char *command = GetCommandLineA();
	const size_t size = strlen(command);
	comparing = size < 4 || strcmp(command + size - 4, "show");
	wchar_t path[MAX_PATH];
	GetTempPathW(MAX_PATH, path);
	folder = std::wstring(path) + L"cxx2013-" + std::to_wstring(GetCurrentProcessId());
	CreateDirectoryW(folder.c_str(), nullptr);
#if RAVEN_CXX_VERSION == 100
	void (*const parts[])() = {numbers_written, numbers_read, conversions, streams, facets, files, only_2010};
#elif RAVEN_CXX_VERSION <= 90
	void (*const parts[])() = {numbers_written, numbers_read, conversions, streams, facets, files, states};
#elif RAVEN_CXX_VERSION == 110
	void (*const parts[])() = {numbers_written, numbers_read, conversions, streams, facets, files, directories, errors, threads, only_2012};
#else
	void (*const parts[])() = {numbers_written, numbers_read, conversions, streams, facets, files, directories, errors, threads};
#endif
	for (const auto part : parts)
		part();
	DeleteFileW((folder + L"\\text.txt").c_str());
	RemoveDirectoryW(folder.c_str());
	if (comparing && lines != _countof(expected) - 1) {
		++different;
		put("FAIL %u lines of %u\r\n", lines, static_cast<unsigned>(_countof(expected) - 1));
	}
	if (comparing && !different)
		put("C++ library of %d: checks passed\r\n", RAVEN_CXX_VERSION == 80 ? 2005 : RAVEN_CXX_VERSION == 90 ? 2008 : RAVEN_CXX_VERSION == 100 ? 2010 : RAVEN_CXX_VERSION == 110 ? 2012 : 2013);
	ExitProcess(different != 0);
}
