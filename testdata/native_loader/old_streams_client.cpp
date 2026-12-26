/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The streams from before the C++ standard library through the names programs import from msvcirt.dll: numbers and texts written and read,
 * buffers over memory, files and the C library's files, held against what Windows' own library answered. */
#define EXPORT __declspec(dllimport)
#include "streams.h"

extern "C" {
int _fltused = 0x9875;
typedef char *va_list;
__declspec(dllimport) void *__stdcall GetStdHandle(unsigned int);
__declspec(dllimport) int __stdcall WriteFile(void *, const void *, unsigned int, unsigned int *, void *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
__declspec(dllimport) int __stdcall DeleteFileA(const char *);
int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
FILE *__cdecl fopen(const char *, const char *);
int __cdecl fclose(FILE *);
size_t __cdecl fread(void *, size_t, size_t, FILE *);
size_t __cdecl fwrite(const void *, size_t, size_t, FILE *);
void __cdecl abort();
void __cdecl __std_terminate() { abort(); }
}
extern "C" const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = { nullptr };
void *__cdecl operator new(size_t size) { return malloc(size); }
void __cdecl operator delete(void *memory) { free(memory); }
void __cdecl operator delete(void *memory, size_t) { free(memory); }

#ifndef SHOW_LINES
#include "old_streams_answers.inc"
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

/* What a stream over memory wrote, its state and its width afterwards. */
static void wrote(const char *what, ostrstream &stream)
{
	const int count = stream.pcount();
	char text[600];
	int at = 0;
	const char *const from = stream.str();
	for (int index = 0; index < count && at < 590; ++index)
		at += from[index] ? (text[at] = from[index], 1) : (text[at] = '\\', text[at + 1] = '0', 2);
	text[at] = '\0';
	stream.rdbuf()->freeze(0);
	note("%s: %d [%s] state %d width %d", what, count, text, stream.rdstate(), stream.width());
}

static const long flag_sets[] = { 0, ios::dec, ios::hex, ios::oct, ios::hex | ios::showbase, ios::hex | ios::showbase | ios::uppercase, ios::oct | ios::showbase,
	ios::showpos, ios::showpos | ios::left, ios::showpos | ios::internal, ios::hex | ios::showbase | ios::internal, ios::hex | ios::oct | ios::showbase,
	ios::hex | ios::showpos, ios::right, ios::left | ios::right, ios::dec | ios::showbase };

template <class N>
static void whole(const char *what, N value)
{
	for (const long &flags : flag_sets)
		for (int width = 0; width <= 9; width += 9) {
			ostrstream stream;
			stream.flags(flags);
			stream.width(width);
			stream.fill('*');
			stream << value << value;
			note("flags %x", stream.flags());
			wrote(what, stream);
		}
}

static void writing()
{
	whole("short", short(-5));
	whole("word", static_cast<unsigned short>(65531));
	whole("int", 0);
	whole("int", 1234567);
	whole("long", -7l);
	whole("unsigned", 4000000000u);
	whole("unsigned long", 77ul);
	static const double values[] = { 0, 1, -1.5, 3.14159265358979, 1234567.891, 1e-7, 6.02e23, 100000, 1e6 };
	static const long forms[] = { 0, ios::fixed, ios::scientific, ios::fixed | ios::scientific, ios::showpoint, ios::showpos, ios::showpoint | ios::fixed,
		ios::uppercase, ios::uppercase | ios::scientific, ios::showpos | ios::internal, ios::left };
	static const int digits[] = { 0, 3, 6, 12, 20, -1 };
	for (const double &value : values)
		for (const long &form : forms)
			for (const int &precision : digits) {
				ostrstream stream;
				stream.flags(form);
				stream.precision(precision);
				stream.width(14);
				stream.fill('.');
				stream << value;
				stream << '|' << float(value);
				note("%x %d", form, precision);
				wrote("fraction", stream);
			}
	static const long sides[] = { 0, ios::left, ios::right, ios::internal, ios::unitbuf };
	for (const long &side : sides) {
		ostrstream stream;
		stream.flags(side);
		stream.width(6);
		stream << "abc" << "de";
		stream.width(4);
		stream << 'x' << '\0';
		stream.width(3);
		stream << '\0';
		stream.width(5);
		stream.put('p').write("wr\0ite", 6);
		stream.width(2);
		stream << static_cast<unsigned char>('u') << static_cast<signed char>('s');
		wrote("texts", stream);
	}
	ostrstream place;
	place << reinterpret_cast<const void *>(0x1234) << endl << ends;
	place.setf(ios::uppercase);
	place << reinterpret_cast<const void *>(0xabcdef) << flush;
	wrote("place", place);
	ostrstream ways;
	ways << hex << 255 << oct << 255 << dec << 255;
	wrote("ways", ways);
	char small[8];
	ostrstream full(small, sizeof small);
	full << "12345" << "67890";
	note("full %d %d %d", full.rdstate(), full.pcount(), full.bad());
	full << 'x';
	full.put('y');
	note("full still %d %d", full.rdstate(), full.pcount());
	full.clear();
	full << 'x';
	note("full again %d %.8s", full.rdstate(), small);
	char added[32] = "start";
	ostrstream more(added, sizeof added, ios::app);
	more << "+more" << ends;
	note("added %s %d", added, more.pcount());
	ostream none(static_cast<streambuf *>(nullptr));
	note("none %d %d %d", none.rdstate(), none.good(), !none);
	none << 5;
	note("none %d", none.rdstate());
	char source_text[] = "copied from here";
	istrstream source(source_text);
	ostrstream copy;
	copy << source.rdbuf();
	wrote("copied", copy);
	copy << source.rdbuf();
	wrote("copied nothing", copy);
}

template <class N>
static void reads(const char *what, const char *text, long flags, const char *form)
{
	/* What goes back to the stream is written there. */
	char all[40], left[40], source[60];
	memcpy(source, text, strlen(text) + 1);
	istrstream stream(source);
	stream.flags(flags);
	N value = N(77);
	stream >> value;
	const int state = stream.rdstate(), count = stream.gcount();
	stream.clear();
	stream.getline(left, sizeof left);
	_snprintf(all, sizeof all, form, value);
	note("%s [%s] %x: %s state %d count %d left [%s] %d", what, text, flags, all, state, count, left, stream.rdstate());
}

static void reading()
{
	static const char *const wholes[] = { "12", "  -34x", "+5,", "0x1F", "017", "09", "zz", "", "2147483647", "2147483648", "-2147483649", "0x", "00012", "1,234",
		"4294967295", "4294967296", "-", "- 5", "--5", "0xg", "08", "32767", "32768", "-32768", "-32769", "65535", "65536", "-1", "12345678901234567890" };
	static const long bases[] = { ios::skipws, ios::skipws | ios::dec, ios::skipws | ios::hex, ios::skipws | ios::oct, 0, ios::skipws | ios::dec | ios::hex };
	for (const char *const &text : wholes)
		for (const long &flags : bases) {
			reads<short>("short", text, flags, "%d");
			reads<unsigned short>("word", text, flags, "%u");
			reads<int>("int", text, flags, "%d");
			reads<unsigned int>("unsigned", text, flags, "%u");
			reads<long>("long", text, flags, "%ld");
			reads<unsigned long>("unsigned long", text, flags, "%lu");
		}
	static const char *const fractions[] = { "1.5", "-2.25e3", "1e", "1e+", "1e+x", ".5", "5.", ".", "e5", "1.2.3", "+7", "-", "1e400", "1E5", "--1", "1.5abc", " 2",
		"3.14159265358979323846264338327950288", "inf", "", "1e5e6", "1-2" };
	for (const char *const &text : fractions) {
		reads<double>("double", text, ios::skipws, "%.10g");
		reads<float>("float", text, ios::skipws, "%.7g");
		reads<long double>("long double", text, 0, "%.10g");
	}
	{
		char stream_text[] = "  word another verylongword x";
		istrstream stream(stream_text);
		char text[20] = "";
		stream >> text;
		note("text [%s] %d %d", text, stream.rdstate(), stream.gcount());
		stream.width(4);
		stream >> text;
		note("text [%s] %d width %d", text, stream.rdstate(), stream.width());
		stream.width(1);
		stream >> text;
		note("text [%s] %d", text, stream.rdstate());
		stream.clear();
		stream >> ws;
		char letter = '?';
		stream >> letter;
		note("letter %c %d", letter, stream.rdstate());
		stream.unsetf(ios::skipws);
		stream.get(letter);
		note("get %c %d %d", letter, stream.gcount(), stream.peek());
		stream.putback('Q');
		note("back %c %d %d", stream.get(), stream.rdstate(), stream.gcount());
		stream >> text;
		stream >> text;
		note("blank first [%s] %d", text, stream.rdstate());
		stream.clear();
		note("tell %d", stream.tellg());
		stream.seekg(2);
		note("seek %c %d", stream.get(), stream.rdstate());
		stream.seekg(-1, ios::end);
		stream >> letter;
		note("last %c %d", letter, stream.rdstate());
		stream >> letter;
		note("after %c %d %d", letter, stream.rdstate(), stream.get());
		stream.clear();
		note("eof %d %d %d", stream.get(), stream.rdstate(), stream.gcount());
		stream.clear();
		letter = 'k';
		stream.get(letter);
		note("eof letter %d %d", letter, stream.rdstate());
		stream.clear();
		note("eof peek %d %d", stream.peek(), stream.rdstate());
		stream.seekg(500);
		note("far %d %d", stream.rdstate(), stream.tellg());
	}
	static const int sizes[] = { 0, 1, 2, 4, 5, 20 };
	for (const int &size : sizes)
		for (int kind = 0; kind < 2; ++kind) {
			char stream_text[] = "abc\n\ndef\nxyz";
			istrstream stream(stream_text);
			for (int times = 0; times < 6; ++times) {
				char text[24] = "~~~~~~~~";
				if (kind)
					stream.getline(text, size);
				else
					stream.get(text, size);
				note("%s %d: [%s] %d count %d next %d", kind ? "getline" : "get", size, text, stream.rdstate(), stream.gcount(), stream.peek());
			}
		}
	{
		char stream_text[] = "one;two;three";
		istrstream stream(stream_text);
		char text[24];
		stream.getline(text, sizeof text, ';');
		note("until [%s] %d", text, stream.gcount());
		stream.ignore(2);
		note("ignored %d %d", stream.gcount(), stream.rdstate());
		stream.ignore(100, ';');
		note("ignored %d %d %c", stream.gcount(), stream.rdstate(), stream.peek());
		stream.read(text, 3);
		note("read %d %d %.3s", stream.gcount(), stream.rdstate(), text);
		stream.read(text, 10);
		note("read %d %d %.2s", stream.gcount(), stream.rdstate(), text);
		stream.ignore(3);
		note("ignored %d %d", stream.gcount(), stream.rdstate());
		stream.clear();
		stream.ignore(3);
		note("ignored %d %d", stream.gcount(), stream.rdstate());
		stream.clear();
		stream.seekg(0);
		strstreambuf into;
		stream.get(into, ';');
		note("into %d %d %d %c", stream.gcount(), stream.rdstate(), into.out_waiting(), stream.peek());
		stream.get(into, ';');
		note("into %d %d", stream.gcount(), stream.rdstate());
		stream.clear();
		stream >> &into;
		note("into %d %d %d", stream.gcount(), stream.rdstate(), into.out_waiting());
		stream.clear();
		stream >> &into;
		note("into %d %d", stream.gcount(), stream.rdstate());
	}
}

/* A buffer that tells what is asked of it. */
class told : public streambuf {
public:
	told() {}
	told(char *buffer, int length) : streambuf(buffer, length) {}
	virtual int overflow(int letter)
	{
		note(" overflow %d", letter);
		if (letter >= 0)
			last = letter;
		return letter == '!' ? EOF : 1;
	}
	virtual int underflow()
	{
		note(" underflow");
		return next < 4 ? "read"[next++] : EOF;
	}
	virtual streampos seekoff(streamoff by, ios::seek_dir from, int which)
	{
		note(" seekoff %d %d %d", by, from, which);
		return by == 99 ? EOF : 5;
	}
	void areas(const char *what)
	{
		const char *const from = base();
		const auto at = [&](const char *place) { return place ? int(place - from) : -1; };
		note("%s: length %d end %d put %d %d %d get %d %d %d none %d in %d out %d", what, blen(), at(ebuf()), at(pbase()), at(pptr()), at(epptr()),
			at(eback()), at(gptr()), at(egptr()), unbuffered(), in_avail(), out_waiting());
	}
	void put_area(int from, int to) { setp(base() + from, base() + to); }
	void get_area(int first, int at, int end) { setg(base() + first, base() + at, base() + end); }
	void none(int value) { unbuffered(value); }
	int reserve() { return allocate(); }
	int last = 0, next = 0;
};

static void buffers()
{
	{
		told buffer;
		buffer.areas("new");
		note("reserve %d", buffer.reserve());
		note("again %d", buffer.reserve());
		buffer.areas("reserved");
		char own[10];
		note("setbuf %d", buffer.setbuf(own, 10) != nullptr);
		buffer.areas("after setbuf");
		note("sync %d", buffer.sync());
	}
	char memory[16] = "0123456789abcde";
	told buffer(memory, 16);
	buffer.areas("own");
	buffer.put_area(8, 12);
	note("sync %d", buffer.sync());
	note("put %d %d", buffer.sputc('A'), buffer.sputc(0x141));
	note("sync %d", buffer.sync());
	note("text %d", buffer.sputn("wxyz!no", 7));
	buffer.areas("written");
	buffer.get_area(0, 2, 6);
	note("sync %d", buffer.sync());
	note("get %d %d %d %d", buffer.sgetc(), buffer.sbumpc(), buffer.snextc(), buffer.sgetc());
	buffer.stossc();
	buffer.areas("read");
	note("back %d", buffer.sputbackc('Z'));
	note("next %d", buffer.snextc());
	note("next %d", buffer.snextc());
	note("next %d", buffer.snextc());
	buffer.areas("past");
	char into[16] = "";
	note("many %d [%s]", buffer.sgetn(into, 8), into);
	buffer.get_area(2, 2, 6);
	note("back %d", buffer.sputbackc('Z'));
	buffer.get_area(2, 1, 6);
	note("back %d", buffer.sputbackc('Z'));
	note("fail %d", buffer.pbackfail('Y'));
	buffer.get_area(0, 3, 6);
	note("fail %d %s", buffer.pbackfail('Y'), memory);
	note("pos %d", buffer.seekpos(7, ios::in));
	note("plain %d", buffer.streambuf::seekoff(1, ios::beg));
	told bare(nullptr, 0);
	bare.areas("bare");
	note("bare %d %d %d %d", bare.sgetc(), bare.sgetc(), bare.sbumpc(), bare.snextc());
	bare.stossc();
	note("bare %d", bare.sgetc());
	note("bare %d", bare.sputc('k'));
	bare.next = 0;
	note("bare many %d", bare.sgetn(into, 3));
	bare.none(0);
	bare.next = 0;
	note("open many %d", bare.sgetn(into, 3));
	told turned(memory, 16);
	note("turned %d", turned.setbuf(nullptr, 0) != nullptr);
	turned.areas("turned");
	told plain;
	note("turned %d", plain.setbuf(nullptr, 5) != nullptr);
	plain.areas("turned plain");
	note("turned %d", plain.setbuf(memory, 5) != nullptr);
	plain.areas("turned back");
}

static void *__cdecl taken(long size)
{
	note(" take %d", size);
	return malloc(size);
}
static void __cdecl given(void *memory)
{
	note(" give %d", memory != nullptr);
	free(memory);
}

static void memory()
{
	{
		strstreambuf buffer(taken, given);
		note("put %d", buffer.sputc('a'));
		note("put %d", buffer.sputn("bcdefgh", 7));
		note("get %d %d", buffer.sgetc(), buffer.in_avail());
		note("wait %d", buffer.out_waiting());
		note("seek %d %d", buffer.seekoff(2, ios::beg, ios::in), buffer.sgetc());
		note("seek %d", buffer.seekoff(0, ios::cur, ios::in | ios::out));
		note("seek %d", buffer.seekoff(3, ios::beg, ios::out));
		note("seek %d %d", buffer.seekoff(40, ios::beg, ios::out), buffer.out_waiting());
		note("seek %d", buffer.seekoff(-1, ios::beg, ios::out));
		note("seek %d", buffer.seekoff(-100, ios::cur, ios::in));
		note("seek %d", buffer.seekoff(0, ios::end, ios::out));
		note("seek %d", buffer.seekoff(0, ios::end, ios::in));
		note("seek %d", buffer.seekoff(0, ios::beg, 0));
		note("sync %d", buffer.sync());
	}
	{
		strstreambuf buffer(5);
		for (int index = 0; index < 3; ++index)
			note("put %d", buffer.sputn("123456", 6));
		note("setbuf %d", buffer.setbuf(nullptr, 30) != nullptr);
		char *const text = buffer.str();
		note("frozen %d", buffer.sputn("0123456789012345678901234567890123456789", 40));
		note("text %.18s", text);
		buffer.freeze(0);
		note("again %d", buffer.sputc('x'));
		note("waits %d", buffer.out_waiting());
	}
	{
		strstreambuf empty;
		note("empty %d %d %d", empty.str() != nullptr, empty.sgetc(), empty.sputc('a'));
		empty.freeze(0);
		note("empty %d %d", empty.sputc('a'), empty.seekoff(0, ios::cur, ios::in));
	}
	{
		char text[16] = "hello world";
		strstreambuf buffer(text, 0), limits(text, -1), put(text, 16, text + 5);
		note("zero %d %d", buffer.in_avail(), buffer.sputc('x'));
		note("less %d %d", limits.in_avail(), limits.sputc('x'));
		note("both %d %d %d %d", put.in_avail(), put.sputc('J'), put.sgetc(), put.seekoff(0, ios::cur, ios::out));
		for (int index = 0; index < 7; ++index)
			put.sbumpc();
		note("follow %d %s", put.sgetc(), text);
		note("back %d %d", put.sputbackc('!'), put.sgetc());
	}
	strstream both;
	both << "12 34 text";
	int one = 0, two = 0;
	char text[12] = "";
	both >> one >> two >> text;
	note("both %d %d %s %d", one, two, text, both.rdstate());
	both.clear();
	both << " 56";
	both >> one;
	note("both %d %d %d %d", one, both.rdstate(), both.tellp(), both.tellg());
}

static const char file_name[] = "old_streams_test.txt";

static void fill_file(const char *text, int size)
{
	FILE *const file = fopen(file_name, "wb");
	fwrite(text, 1, size, file);
	fclose(file);
}

static void show_file(const char *what)
{
	char bytes[200], text[500];
	FILE *const file = fopen(file_name, "rb");
	int at = 0;
	const int count = file ? int(fread(bytes, 1, sizeof bytes, file)) : -1;
	if (file)
		fclose(file);
	for (int index = 0; index < count && index < 100; ++index)
		at += bytes[index] < ' ' ? _snprintf(text + at, 6, "<%d>", bytes[index]) : (text[at] = bytes[index], 1);
	text[at] = '\0';
	note("%s: %d %s", what, count, text);
}

static void files()
{
	for (int there = 0; there < 2; ++there)
		for (int mode = 0; mode < 256; ++mode) {
			if (there)
				fill_file("a\r\nb", 4);
			else
				DeleteFileA(file_name);
			int opened, place = -2, letter = -2;
			{
				filebuf file;
				opened = file.open(file_name, mode) != nullptr;
				if (opened) {
					place = file.seekoff(0, ios::cur, ios::in);
					letter = file.sputc('Z');
					file.close();
				}
			}
			note("mode %x there %d: opened %d at %d put %d", mode, there, opened, place, letter);
			show_file("then");
		}
	static const int sharings[] = { filebuf::sh_none, filebuf::sh_read, filebuf::sh_write, filebuf::sh_read | filebuf::sh_write, 0 };
	fill_file("shared", 6);
	for (const int &first : sharings) {
		filebuf one, reader, writer;
		note("share %d", one.open(file_name, ios::in | ios::out, first) != nullptr);
		note("reader %d writer %d", reader.open(file_name, ios::in) != nullptr, writer.open(file_name, ios::out | ios::ate) != nullptr);
	}
	fill_file("line one\r\nline two\r\n\r\nlast", 25);
	{
		ifstream file(file_name);
		char text[40];
		note("open %d %d %d %d", file.is_open(), file.rdstate(), file.flags(), file.delbuf());
		file.getline(text, sizeof text);
		note("line [%s] %d tell %d", text, file.gcount(), file.tellg());
		file.getline(text, sizeof text);
		note("line [%s] %d tell %d", text, file.gcount(), file.tellg());
		file.seekg(5);
		file >> text;
		note("word [%s] waits %d", text, file.rdbuf()->in_avail());
		note("mode %x", file.setmode(filebuf::binary));
		note("mode %x", file.setmode(5));
		file.getline(text, sizeof text);
		note("line %d %d tell %d", int(strlen(text)), file.gcount(), file.tellg());
		note("setbuf %d %d", file.setbuf(text, 10) != nullptr, file.rdstate());
		file.clear();
		file.open(file_name, ios::in);
		note("twice %d", file.rdstate());
		file.close();
		note("closed %d %d %d", file.rdstate(), file.is_open(), file.fd());
		file.close();
		note("again %d", file.rdstate());
		file.clear();
		note("no file %d %d", file.get(), file.rdstate());
	}
	{
		ofstream file;
		note("new %d %d %d", file.is_open(), file.rdstate(), file.fd());
		file.open(file_name, 0);
		file << "written " << 42 << endl << "more";
		note("tell %d", file.tellp());
		file.seekp(-2, ios::cur);
		file << "XY and";
		note("state %d", file.rdstate());
	}
	show_file("written");
	{
		ofstream file(file_name, ios::app);
		file << "\nadded";
		note("tell %d", file.tellp());
	}
	show_file("added");
	{
		fstream file(file_name, ios::in | ios::out);
		char text[40];
		file >> text;
		note("both %s %d", text, file.rdstate());
		file.seekp(0);
		file << "WRITTEN";
		file.seekg(0);
		file >> text;
		note("both %s %d", text, file.rdstate());
	}
	{
		ifstream missing("no such file here.txt", ios::nocreate);
		note("missing %d %d", missing.rdstate(), missing.is_open());
		char text[4];
		filebuf file;
		file.setbuf(text, 4);
		file.open(file_name, ios::in | ios::out | ios::binary);
		note("small %d %d %d", file.sgetc(), file.in_avail(), file.sputn("0123456789", 10));
		note("small %d %d", file.out_waiting(), file.seekoff(0, ios::cur, ios::in));
		note("small %d %d", file.sbumpc(), file.sync());
		note("small %d", file.sbumpc());
		filebuf attached;
		note("attach %d", attached.attach(file.fd()) != nullptr);
		note("attach %d", attached.attach(1) != nullptr);
		note("attached %d %d", attached.is_open(), attached.fd() == file.fd());
		filebuf bare;
		bare.setbuf(nullptr, 0);
		bare.open(file_name, ios::in);
		note("bare %d %d %d", bare.sgetc(), bare.in_avail(), bare.sbumpc());
		note("bare %d %d", bare.sbumpc(), bare.seekoff(0, ios::cur, ios::in));
		note("nothing %d", filebuf().close() != nullptr);
		note("nothing %d %d %d", filebuf().sync(), filebuf().underflow(), filebuf().overflow('a'));
	}
	show_file("small");
	fill_file("standard\r\nfile text", 19);
	{
		FILE *const file = fopen(file_name, "r+");
		stdiobuf buffer(file);
		note("std %d %d %d", buffer.sgetc(), buffer.sbumpc(), buffer.stdiofile() == file);
		note("std %d", buffer.setrwbuf(6, 4));
		note("std %d %d", buffer.sbumpc(), buffer.in_avail());
		note("std back %d %d", buffer.sputbackc('q'), buffer.sbumpc());
		note("std sync %d %d", buffer.sync(), buffer.in_avail());
		note("std seek %d %d", buffer.seekoff(4, ios::beg, ios::in), buffer.sgetc());
		buffer.seekoff(0, ios::beg, ios::in);
		note("std put %d %d", buffer.sputn("STAND", 5), buffer.out_waiting());
		note("std none %d", buffer.setrwbuf(0, 0));
		note("std put %d", buffer.sputc('!'));
		buffer.sync();
		fclose(file);
	}
	show_file("standard");
	{
		FILE *const file = fopen(file_name, "r");
		stdiostream stream(file);
		char text[20];
		stream >> text;
		note("stream %s %d %d", text, stream.rdstate(), stream.gcount());
		stream.getline(text, sizeof text);
		stream.getline(text, sizeof text);
		note("stream %s %d", text, stream.rdstate());
	}
	DeleteFileA(file_name);
}

/* What only the streams' own children see. */
class inner : public iostream {
public:
	inner() {}
	explicit inner(streambuf *buffer) : ios(buffer), iostream(buffer) {}
	void start(streambuf *buffer) { init(buffer); }
	void plain() { assign_default(); }
	void take(iostream &other) { iostream::operator=(static_cast<inner &>(other)); }
	void take(streambuf *buffer) { iostream::operator=(buffer); }
	void copy(const inner &other) { ios::operator=(other); }
};

static void show(const char *what, inner &stream)
{
	note("%s: state %d flags %x width %d precision %d fill %d owned %d tie %d buffer %d count %d", what, stream.rdstate(), stream.flags(), stream.width(),
		stream.precision(), stream.fill(), stream.delbuf(), stream.tie() != nullptr, stream.rdbuf() != nullptr, stream.gcount());
}

static void states()
{
	strstreambuf buffer, second;
	inner stream;
	show("new", stream);
	stream.start(&buffer);
	show("started", stream);
	stream.start(nullptr);
	show("stopped", stream);
	stream.clear();
	stream.take(&buffer);
	show("taken", stream);
	stream.flags(ios::hex | ios::left);
	stream.width(3);
	stream.precision(9);
	stream.fill('x');
	stream.tie(&cout);
	stream.clear(ios::failbit);
	show("set", stream);
	inner other(&second);
	show("other", other);
	other.copy(stream);
	show("copied", other);
	other.take(stream);
	show("took", other);
	note("same %d", other.rdbuf() == stream.rdbuf());
	stream.plain();
	show("plain", stream);
	note("setf %x %x", stream.setf(ios::showbase), stream.setf(ios::oct, ios::basefield));
	note("unsetf %x %x", stream.unsetf(ios::showbase), stream.flags());
	for (int state = 0; state < 8; ++state) {
		stream.clear(state);
		note("state %d: good %d eof %d fail %d bad %d not %d is %d", state, stream.good(), stream.eof(), stream.fail(), stream.bad(), !stream,
			static_cast<void *>(stream) != nullptr);
	}
	stream.clear();
	note("ipfx %d %d", stream.ipfx(1), stream.opfx());
	stream.osfx();
	stream.isfx();
	stream.clear(ios::eofbit);
	note("ipfx %d %d", stream.ipfx(1), stream.rdstate());
	stream.clear(ios::eofbit);
	note("opfx %d %d", stream.opfx(), stream.rdstate());
	const int first = ios::xalloc();
	note("xalloc %d", first);
	stream.iword(first) = 55;
	note("iword %d", other.iword(first));
	for (int index = 0; index < 9; ++index)
		note("xalloc %d", ios::xalloc());
	for (int index = 0; index < 4; ++index)
		note("bitalloc %x", ios::bitalloc());
	stream.setlock();
	stream.lock();
	stream.unlock();
	stream.lockbuf();
	stream.unlockbuf();
	stream.clrlock();
	stream.clrlock();
	stream.lock();
	stream.unlock();
	note("standard %x %x %x %x", cin.flags(), cout.flags(), cerr.flags(), clog.flags());
	note("standard ties %d %d %d %d", cin.tie() == &cout, cout.tie() != nullptr, cerr.tie() == &cout, clog.tie() == &cout);
	note("standard states %d %d %d %d owned %d %d", cin.rdstate(), cout.rdstate(), cerr.rdstate(), clog.rdstate(), cin.delbuf(), cout.delbuf());
	{
		ostrstream made;
		Iostream_init zero(made, 0), some(made, 1), less(made, -1), plain;
		note("init %x %d %d", made.flags(), made.tie() == &cout, made.delbuf());
	}
	{
		ostrstream target, made;
		ostream_withassign assigned(target.rdbuf()), copy(assigned);
		assigned << 12;
		assigned = made.rdbuf();
		assigned << 34;
		copy << 56;
		wrote("target", target);
		wrote("made", made);
		istream_withassign from;
		note("from %d %x", from.rdstate(), from.flags());
		from = target.rdbuf();
		note("from %d %x", from.rdstate(), from.flags());
	}
	const char *const words = "what went wrong";
	const exception none, some(words), copy(some);
	const logic_error logic(words);
	note("errors [%s] [%s] [%s] [%s]", none.what(), some.what(), copy.what(), logic.what());
	try {
		throw logic_error(words);
	} catch (const exception &error) {
		note("caught %s", error.what());
	}
}

extern "C" void __cdecl mainCRTStartup()
{
	writing();
	reading();
	buffers();
	memory();
	files();
	states();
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
