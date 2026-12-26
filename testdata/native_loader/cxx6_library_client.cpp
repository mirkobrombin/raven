/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The C++ library of Visual C++ 6 through the names its programs import: texts, streams, numbers, files, locales, errors and complex
 * numbers, held against what Windows' own library answered. Built without optimization, so that every member is called in the library. */
#define EXPORT __declspec(dllimport)
#include "operators.h"
#include "errors.h"
#define IMPORTED
#define LETTER char
#include "instances.h"
#undef LETTER
#define WIDE
#define LETTER wchar_t
#include "instances.h"
#include "exception.cpp"

extern "C" {
int _fltused = 0x9875;
typedef char *va_list;
__declspec(dllimport) void *__stdcall GetStdHandle(unsigned int);
__declspec(dllimport) int __stdcall WriteFile(void *, const void *, unsigned int, unsigned int *, void *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
__declspec(dllimport) int __stdcall DeleteFileA(const char *);
int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
}
extern "C" void __cdecl abort();
extern "C" void __cdecl __std_terminate() { abort(); }
extern "C" const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = { nullptr };
void *__cdecl operator new(size_t size) { return malloc(size); }
void __cdecl operator delete(void *memory) { free(memory); }
void __cdecl operator delete(void *memory, size_t) { free(memory); }

#ifndef SHOW_LINES
#include "cxx6_library_answers.inc"
#endif
static unsigned int line_number, good, bad;

static void write(const char *text, int length)
{
	unsigned int done;
	WriteFile(GetStdHandle(-11), text, length, &done, nullptr);
}

/* One line, by its sum; zero stands for one that nobody expects to be the same. */
static void note(const char *format, ...)
{
	char text[2048], where[64];
	va_list values;
	__builtin_va_start(values, format);
	int length = _vsnprintf(text, sizeof text - 2, format, values);
	__builtin_va_end(values);
	if (length < 0)
		length = sizeof text - 2;
	text[length++] = '\n';
#ifdef SHOW_LINES
	write(text, length);
	(void)where;
#else
	unsigned int sum = 2166136261u;
	for (int at = 0; at < length; ++at)
		sum = (sum ^ static_cast<unsigned char>(text[at])) * 16777619u;
	const unsigned int expected = line_number < sizeof answers / sizeof *answers ? answers[line_number] : 1;
	if (expected && expected != sum) {
		++bad;
		write(where, _snprintf(where, sizeof where, "FAIL line %u: ", line_number + 1));
		write(text, length);
	} else
		++good;
#endif
	++line_number;
}

using namespace std;

static void texts()
{
	string one("hello"), two(one), three(5, 'x'), four("world wide", 5);
	note("text %s %s %s %s %d %d", one.c_str(), two.c_str(), three.c_str(), four.c_str(), int(one.size()), int(one.capacity()));
	note("shared %d", one.c_str() == two.c_str());
	two[0] = 'J';
	note("own %s %s %d", one.c_str(), two.c_str(), one.c_str() == two.c_str());
	const string five(two);
	note("frozen %d", five.c_str() == two.c_str());
	one += ' ';
	one += four;
	one.append(3, '!').append("abcdef", 2).append(four, 1, 2);
	note("added %s %d %d", one.c_str(), int(one.size()), int(one.capacity()));
	note("found %d %d %d %d %d %d", int(one.find("wor")), int(one.find('o')), int(one.rfind('o')), int(one.find("zz")), int(one.find_first_of("xyzl")),
		int(one.find_last_of("!")));
	note("not %d %d %d %d", int(one.find_first_not_of("hel")), int(one.find_last_not_of("or")), int(one.find("", 3)), int(one.rfind("")));
	one.insert(5, ",").insert(size_t(0), 2, '>').insert(1, "abc", 2).insert(3, four, 0, 3);
	note("put in %s", one.c_str());
	one.erase(3, 4).replace(0, 2, "<<<<").replace(size_t(1), size_t(1), size_t(3), '-');
	note("changed %s %d", one.c_str(), int(one.size()));
	note("part %s|%s|", one.substr(2, 5).c_str(), one.substr(one.size()).c_str());
	note("order %d %d %d %d %d", four.compare("world"), four.compare("worle"), four.compare(0, 3, "wor"), string("a").compare(string("ab")),
		string("b").compare("ab"));
	note("signs %d%d%d%d%d%d", four == string("world"), four != "world", string("a") < "b", "b" < string("a"), string("b") >= string("b"),
		string("a") > "b");
	note("sum %s %s %s", (one + four).c_str(), ("x" + four + "y").c_str(), ('(' + four + ')').c_str());
	static const int sizes1[] = { 31, 32, 63, 64, 100, 200 };
	for (const int size : sizes1) {
		string grown;
		grown.assign(size, 'g');
		const int room = int(grown.capacity());
		grown.append(1, 'h');
		note("room %d %d %d", size, room, int(grown.capacity()));
		grown.resize(3);
		note("less %s %d", grown.c_str(), int(grown.capacity()));
	}
	string reserved;
	reserved.reserve(77);
	note("reserved %d %d", int(reserved.size()), int(reserved.capacity()));
	reserved.reserve();
	note("again %d", int(reserved.capacity()));
	char copied[8] = "-------";
	note("copied %d %s", int(four.copy(copied, 3, 1)), copied);
	one.swap(four);
	note("swapped %s %s", one.c_str(), four.c_str());
	one = one.c_str() + 2;
	note("from itself %s", one.c_str());
	one.insert(1, one).append(one, 0, 2);
	note("into itself %s", one.c_str());
	note("empty %d %d %s|", string().empty(), int(string().capacity()), string().c_str());
	const string constant("const");
	note("at %c %c %d", constant.at(2), constant[1], constant[5]);
	try {
		constant.at(9);
	} catch (const out_of_range &error) {
		note("error %s", error.what());
	}
	try {
		constant.substr(7);
	} catch (const exception &error) {
		note("error %s", error.what());
	}
	try {
		string().append(string::npos, 'x');
	} catch (const length_error &error) {
		note("error %s", error.what());
	}
	wstring wide(L"wide text");
	wide += L" more";
	note("wide %d %d %d %d", int(wide.size()), int(wide.find(L"text")), wide[2], int(wide.capacity()));
}

template <class N>
static void number(const char *name, N value, int flags, int precision, int width, char fill)
{
	ostringstream to;
	to.flags(flags);
	to.precision(precision);
	to.width(width);
	to.fill(fill);
	to << value;
	note("%s %x %d %d [%s] %d %d", name, flags, precision, width, to.str().c_str(), int(to.width()), to.rdstate());
}

static void numbers()
{
	static const int kinds[] = { ios_base::dec, ios_base::hex | ios_base::showbase, ios_base::oct | ios_base::showbase | ios_base::uppercase,
		ios_base::hex | ios_base::uppercase | ios_base::showbase | ios_base::internal, ios_base::dec | ios_base::showpos | ios_base::left,
		ios_base::dec | ios_base::showpos | ios_base::internal, 0 };
	for (const int kind : kinds) {
		number("int", 12345, kind, 6, 10, '*');
		number("minus", -77, kind, 6, 8, '.');
		number("zero", 0, kind, 6, 0, ' ');
		number("unsigned", 4000000000u, kind, 6, 14, '_');
		number("short", short(-3), kind, 6, 0, ' ');
		number("long", -2147483647L - 1, kind, 6, 13, ' ');
		number("bool", true, kind | ios_base::boolalpha, 6, 6, '~');
	}
	static const double values[] = { 0, 1, -1.5, 3.14159265358979, 1234567.891, 1e-7, 6.02e23, 1e100, -0.000123456, 100, 0.5 };
	static const int forms[] = { 0, ios_base::fixed, ios_base::scientific, ios_base::showpoint, ios_base::scientific | ios_base::uppercase,
		ios_base::fixed | ios_base::showpos | ios_base::internal, ios_base::uppercase | ios_base::left };
	for (const int form : forms)
		for (const double value : values) {
			number("double", value, form, 6, 0, ' ');
			number("double", value, form, 0, 12, '#');
			number("double", value, form, 12, 5, '#');
		}
	number("many", 1.0 / 3, ios_base::fixed, 40, 0, ' ');
	number("many", 1.0 / 3, 0, 40, 0, ' ');
	number("float", 0.1f, 0, 9, 0, ' ');
	const double zero = 0;
	number("infinite", 1 / zero, 0, 6, 0, ' ');
	number("infinite", -1 / zero, ios_base::fixed, 6, 12, ' ');
	number("text", "abc", ios_base::left, 6, 6, '.');
	number("text", "abc", 0, 6, 6, '.');
	number("text", "abcdef", 0, 6, 3, '.');
	number("letter", 'c', 0, 6, 4, '.');
	number("string", string("str"), ios_base::internal, 6, 6, '.');
	wostringstream wide;
	wide.width(9);
	wide.fill(L'.');
	wide << -1234;
	wide << L" and " << 2.5;
	string narrow;
	for (size_t at = 0; at < wide.str().size(); ++at)
		narrow += char(wide.str()[at]);
	note("wide %s", narrow.c_str());
}

template <class N>
static void reads(const char *name, const char *text, int flags, const char *format)
{
	istringstream from((string(text)));
	from.flags(flags);
	N value = N(99);
	from >> value;
	char shown[64];
	_snprintf(shown, sizeof shown, format, value);
	const int state = from.rdstate();
	from.clear();
	note("%s %x [%s] %s state %d next %d", name, flags, text, shown, state, from.get());
}

static void reading()
{
	enum { DEC = ios_base::dec | ios_base::skipws, HEX = ios_base::hex | ios_base::skipws, OCT = ios_base::oct | ios_base::skipws, ANY = ios_base::skipws };
	static const char *const wholes[] = { "12", "  -34x", "+5,", "0x1F", "017", "09", "zz", "", "2147483647", "2147483648", "-2147483649", "0x", "00012",
		"1,234", "4294967295", "4294967296", "-" };
	static const int bases[] = { int(DEC), int(HEX), int(OCT), int(ANY) };
	for (const char *const text : wholes)
		for (const int flags : bases) {
			reads<int>("int", text, flags, "%d");
			reads<unsigned int>("unsigned", text, flags, "%u");
		}
	static const char *const texts3[] = { "32767", "32768", "-32768", "-32769", "65535", "65536", "-1" };
	for (const char *const text : texts3) {
		reads<short>("short", text, DEC, "%d");
		reads<unsigned short>("word", text, DEC, "%u");
	}
	static const char *const texts4[] = { "1.5", "-2.25e3", "1e", "1e+", ".5", "5.", ".", "1e400", "1e-400", "0.0001", "+7", "1.5abc", "e5", "00.10", "1e5x",
			 "123456789012345678901234567890" };
	for (const char *const text : texts4) {
		reads<double>("double", text, DEC, "%.17g");
		reads<float>("float", text, DEC, "%.9g");
	}
	static const char *const texts5[] = { "0", "1", "2", "true", "false", "tru", "x" };
	for (const char *const text : texts5) {
		reads<bool>("bool", text, DEC, "%d");
		reads<bool>("name", text, DEC | ios_base::boolalpha, "%d");
	}
	istringstream words(string("alpha beta  gamma\ndelta\n\nlast"));
	string word, line;
	char letters[4], letter = '?';
	words >> word >> letter;
	note("words %s %c %d", word.c_str(), letter, words.rdstate());
	words.width(4);
	words >> letters;
	note("short word %s %d %d", letters, int(words.width()), words.rdstate());
	getline(words, line);
	note("rest [%s] %d", line.c_str(), words.rdstate());
	getline(words, line);
	note("line [%s] %d", line.c_str(), words.rdstate());
	getline(words, line);
	note("no line [%s] %d", line.c_str(), words.rdstate());
	getline(words, line, 's');
	note("until [%s] %d", line.c_str(), words.rdstate());
	getline(words, line);
	note("last [%s] %d", line.c_str(), words.rdstate());
	getline(words, line);
	note("over [%s] %d", line.c_str(), words.rdstate());
	istringstream raw(string("0123456789\nabc\n"));
	char part[8];
	raw.read(part, 3);
	note("read %.3s %d", part, int(raw.gcount()));
	note("peek %c %d %d", raw.peek(), int(raw.tellg()), int(raw.gcount()));
	raw.get(part, 4);
	note("get %s %d %d", part, int(raw.gcount()), raw.rdstate());
	raw.unget();
	raw.putback('4');
	note("back %d %d", int(raw.tellg()), raw.rdstate());
	raw.getline(part, 4);
	note("getline %s %d %d", part, int(raw.gcount()), raw.rdstate());
	raw.clear();
	raw.ignore(100, '\n');
	note("ignored %d %d", int(raw.gcount()), int(raw.tellg()));
	raw.getline(part, 8);
	note("getline %s %d %d", part, int(raw.gcount()), raw.rdstate());
	note("some %d %d", int(raw.readsome(part, 5)), raw.rdstate());
	raw.clear();
	raw.seekg(-4, ios_base::end);
	note("seek %d %c", int(raw.tellg()), raw.get());
	raw.seekg(100, ios_base::beg);
	note("bad seek %d %d", raw.rdstate(), int(raw.tellg()));
}

static void memory()
{
	stringstream both;
	both << "one " << 2 << ' ' << 3.5;
	string word;
	int whole = 0;
	double real = 0;
	both >> word >> whole >> real;
	note("both %s %d %g %d", word.c_str(), whole, real, both.rdstate());
	both.clear();
	both << " more";
	both >> word;
	note("both %s %d [%s]", word.c_str(), both.rdstate(), both.str().c_str());
	both.str(string("fresh start"));
	both.clear();
	both.seekp(2, ios_base::beg);
	both << "XY";
	note("both [%s] %d %d", both.str().c_str(), int(both.tellp()), int(both.tellg()));
	ostringstream at_end(string("begin"), ios_base::out | ios_base::ate), over(string("begin"));
	at_end << "+end";
	over << "+e";
	note("ends [%s] [%s]", at_end.str().c_str(), over.str().c_str());
	ostringstream added(string("begin"), ios_base::out | ios_base::app);
	added << "+end";
	note("added [%s] %d", added.str().c_str(), int(added.tellp()));
	ostringstream copied;
	copied << string("a stream into a stream");
	ostringstream into;
	istringstream source(copied.str());
	note("source %d [%s] %d %c", source.rdstate(), source.str().c_str(), int(source.rdbuf()->in_avail()), source.rdbuf()->sgetc());
	into << source.rdbuf();
	note("poured [%s]", into.str().c_str());
}

static void files()
{
	const char *const path = "cxx6-library.txt";
	{
		ofstream to(path);
		note("open %d %d", to.is_open(), to.rdstate());
		to << "first line\nsecond " << 42 << '\n' << string("third") << '\n';
		note("at %d", int(to.tellp()));
	}
	{
		ifstream from(path);
		string line;
		int count = 0;
		while (getline(from, line))
			note("file %d %s", ++count, line.c_str());
		note("end %d", from.rdstate());
		from.clear();
		from.seekg(6, ios_base::beg);
		from >> line;
		note("seek %s %d", line.c_str(), int(from.tellg()));
		from.seekg(-3, ios_base::cur);
		note("back %c %c", from.get(), from.peek());
		from.close();
		note("closed %d %d", from.is_open(), from.rdstate());
	}
	{
		fstream both(path, ios_base::in | ios_base::out | ios_base::binary | ios_base::ate);
		note("size %d", int(both.tellg()));
		both.seekp(0, ios_base::beg);
		both << "FIRST";
		both.seekg(0, ios_base::beg);
		string line;
		getline(both, line);
		note("both %s", line.c_str());
	}
	{
		wofstream wide(path);
		wide << L"wide " << 7;
		wide.close();
		ifstream from(path, ios_base::in | ios_base::binary);
		char text[32] = "";
		from.read(text, 31);
		note("wide file [%s] %d", text, int(from.gcount()));
	}
	ifstream none("no such file");
	note("none %d %d", none.is_open(), none.rdstate());
	DeleteFileA(path);
}

static void places()
{
	const locale classic = locale::classic(), copy = classic;
	note("locale %s %d", classic.name().c_str(), classic == copy);
	const ctype<char> &letters = use_facet<ctype<char>>(classic);
	note("letters %c %c %d %d %d", letters.toupper('q'), letters.tolower('Q'), letters.is(ctype_base::alpha, 'x'), letters.is(ctype_base::digit, 'x'),
		letters.is(ctype_base::space, '\t'));
	const numpunct<char> &marks = use_facet<numpunct<char>>(classic);
	note("marks %c %d [%s] %s %s", marks.decimal_point(), marks.thousands_sep(), marks.grouping().c_str(), marks.truename().c_str(), marks.falsename().c_str());
	const collate<char> &order = use_facet<collate<char>>(classic);
	const char one[] = "apple", two[] = "Banana";
	note("order %d %d %d", order.compare(one, one + 5, two, two + 6), order.compare(one, one + 2, one, one + 5), int(order.hash(one, one + 5)));
	note("key %s", order.transform(one, one + 5).c_str());
	const moneypunct<char, false> &money = use_facet<moneypunct<char, false>>(classic);
	note("money %d %d %d [%s] [%s] [%s] %.4s %.4s", money.frac_digits(), money.decimal_point(), money.thousands_sep(), money.curr_symbol().c_str(),
		money.positive_sign().c_str(), money.negative_sign().c_str(), money.pos_format().field, money.neg_format().field);
	const time_get<char> &days = use_facet<time_get<char>>(classic);
	note("days %d", days.date_order());
	static const char *const texts6[] = { "12/25/26", "3/4/1999", "13/1/20", "5-6-7", "Jan 5 2001" };
	for (const char *const text : texts6) {
		istringstream from((string(text)));
		tm read = {};
		int state = 0;
		days.get_date(istreambuf_iterator<char>(from.rdbuf()), istreambuf_iterator<char>(), from, state, &read);
		note("date %s %d %d %d state %d", text, read.tm_mon, read.tm_mday, read.tm_year, state);
	}
	static const char *const texts7[] = { "12:34:56", "25:00:00", "1:2", "7:08:09 pm" };
	for (const char *const text : texts7) {
		istringstream from((string(text)));
		tm read = {};
		int state = 0;
		days.get_time(istreambuf_iterator<char>(from.rdbuf()), istreambuf_iterator<char>(), from, state, &read);
		note("time %s %d %d %d state %d", text, read.tm_hour, read.tm_min, read.tm_sec, state);
	}
	static const char *const texts8[] = { "Mon", "Monday", "Sund", "Tuesdayish", "sun" };
	for (const char *const text : texts8) {
		istringstream from((string(text)));
		tm read = {};
		int state = 0;
		days.get_weekday(istreambuf_iterator<char>(from.rdbuf()), istreambuf_iterator<char>(), from, state, &read);
		note("day %s %d state %d", text, read.tm_wday, state);
	}
	static const char *const texts9[] = { "99", "1999", "2004", "4", "150", "2036", "1899" };
	for (const char *const text : texts9) {
		istringstream from((string(text)));
		tm read = {};
		int state = 0;
		days.get_year(istreambuf_iterator<char>(from.rdbuf()), istreambuf_iterator<char>(), from, state, &read);
		note("year %s %d state %d", text, read.tm_year, state);
	}
	tm when = {};
	when.tm_year = 99, when.tm_mon = 6, when.tm_mday = 4, when.tm_hour = 15, when.tm_min = 7, when.tm_wday = 0, when.tm_yday = 184;
	ostringstream to;
	const char format[] = "%A %d %B %Y, %I:%M %p %j %% %#d %";
	use_facet<time_put<char>>(classic).put(ostreambuf_iterator<char>(to.rdbuf()), to, &when, format, format + sizeof format - 1);
	note("put [%s]", to.str().c_str());
	const locale mixed = locale::classic();
	try {
		const locale wrong("no such place");
	} catch (const runtime_error &error) {
		note("error %s", error.what());
	}
	note("global %s", locale().name().c_str());
}

static int events[4];
static void __cdecl heard(ios_base::event what, ios_base &, int index) { events[what] += index; }

static void states()
{
	ostringstream to;
	const int slot = ios_base::xalloc(), next = ios_base::xalloc();
	to.iword(next) = 5;
	to.pword(slot) = &to;
	to.register_callback(heard, 10);
	note("words %d %ld %d", next - slot, to.iword(next), to.pword(slot) == &to);
	ostringstream other;
	other.copyfmt(to);
	note("copied %ld %d %d %d", other.iword(next), events[0], events[1], events[2]);
	other.imbue(locale::classic());
	note("imbued %d", events[1]);
	to.setf(ios_base::hex, ios_base::basefield);
	note("flags %x %x", to.flags(), to.setf(ios_base::showpos));
	to.exceptions(ios_base::failbit | ios_base::badbit);
	try {
		to.setstate(ios_base::failbit);
	} catch (const ios_base::failure &error) {
		note("failure %s %d", error.what(), to.rdstate());
	}
	try {
		to.clear(ios_base::badbit);
	} catch (const exception &error) {
		note("failure %s %d", error.what(), to.rdstate());
	}
	try {
		throw bad_alloc();
	} catch (const exception &error) {
		note("none left %s", error.what());
	}
	cout.flush();
	note("standard %x %x %d %d", cout.flags(), cerr.flags() & ios_base::unitbuf, cin.tie() == &cout, int(cout.precision()));
	ostringstream manipulated;
	manipulated.fill('0');
	manipulated << "";
	note("fill %c %c", manipulated.fill(), manipulated.widen('w'));
}

extern "C" void __cdecl mainCRTStartup()
{
	{
		const ios_base::Init start;
		texts();
		numbers();
		reading();
		memory();
		files();
		places();
		states();
	}
	char text[64];
#ifndef SHOW_LINES
	if (line_number != sizeof answers / sizeof *answers)
		write(text, _snprintf(text, sizeof text, "FAIL %u lines of %d\n", line_number, int(sizeof answers / sizeof *answers)));
	else if (!bad)
		write(text, _snprintf(text, sizeof text, "%u checks passed\n", good));
#else
	(void)text;
#endif
	ExitProcess(0);
}
