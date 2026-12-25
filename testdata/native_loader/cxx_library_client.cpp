// A program of Visual C++ as programs ship: linked to msvcp140.dll, its satellites and the runtime's libraries, none of which it brings.
// Strings, streams and numbers, containers, exceptions kept and thrown on another thread, locks and waits, files, times and the special
// functions, each through the libraries. scripts/provision-cxx.py builds it on Windows; it says which check failed first.
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <codecvt>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iomanip>
#include <iostream>
#include <locale>
#include <map>
#include <memory_resource>
#include <mutex>
#include <random>
#include <shared_mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <typeinfo>
#include <vector>

static int check;
#define CHECK(condition) do { ++check; if (!(condition)) { std::printf("C++ library: check %d failed: %s\n", check, #condition); return check; } } while (0)

struct Counted {
	static inline int alive;
	Counted() { ++alive; }
	~Counted() { --alive; }
};

struct Shape {
	virtual ~Shape() = default;
	virtual int sides() const { return 0; }
};
struct Square : Shape {
	int sides() const override { return 4; }
};

static void deep(int level)
{
	Counted counted;
	if (!level)
		throw std::out_of_range("too deep");
	deep(level - 1);
}

static int text()
{
	std::ostringstream out;
	out << "n=" << 42 << ' ' << std::hex << 255 << ' ' << std::dec << std::fixed << std::setprecision(3) << 3.14159 << ' ' << std::boolalpha << true;
	CHECK(out.str() == "n=42 ff 3.142 true");
	std::istringstream in("17 2.5 word");
	int whole = 0;
	double part = 0;
	std::string word;
	in >> whole >> part >> word;
	CHECK(whole == 17 && part == 2.5 && word == "word" && in.eof());
	std::wostringstream wide;
	wide << L"wide " << 7;
	CHECK(wide.str() == L"wide 7");
	CHECK(std::to_string(-12) == "-12" && std::stod("1.25") == 1.25);
	char digits[64];
	const auto made = std::to_chars(digits, digits + sizeof digits, 0.1);
	CHECK(std::string(digits, made.ptr) == "0.1");
	const std::locale classic = std::locale::classic();
	CHECK(std::use_facet<std::ctype<char>>(classic).toupper('q') == 'Q' && std::isdigit('5', classic));
	return 0;
}
