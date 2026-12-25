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

static int exceptions()
{
	try {
		deep(5);
		return ++check;
	} catch (const std::logic_error &error) {
		CHECK(std::string(error.what()) == "too deep" && !Counted::alive);
	}
	std::exception_ptr kept;
	std::thread([&kept] {
		try {
			throw std::runtime_error("from a thread");
		} catch (...) {
			kept = std::current_exception();
		}
	}).join();
	CHECK(kept);
	try {
		std::rethrow_exception(kept);
	} catch (const std::exception &error) {
		CHECK(std::string(error.what()) == "from a thread");
	}
	try {
		std::vector<int>().at(3);
		return ++check;
	} catch (const std::out_of_range &) {
	}
	try {
		const Shape shape;
		(void)dynamic_cast<const Square &>(static_cast<const Shape &>(shape));
		return ++check;
	} catch (const std::bad_cast &) {
	}
	const std::unique_ptr<Shape> square = std::make_unique<Square>();
	CHECK(dynamic_cast<Square *>(square.get()) && std::string(typeid(*square).name()) == "struct Square");
	const std::error_code missing(2, std::system_category());
	CHECK(missing == std::errc::no_such_file_or_directory && !missing.message().empty());
	CHECK(!std::uncaught_exceptions());
	return 0;
}

static int threads()
{
	std::mutex lock;
	std::condition_variable ready;
	std::atomic<int> sum = 0;
	bool go = false;
	std::vector<std::thread> workers;
	for (int number = 1; number <= 4; ++number)
		workers.emplace_back([&, number] {
			std::unique_lock held(lock);
			ready.wait(held, [&] { return go; });
			sum += number;
		});
	{
		const std::lock_guard held(lock);
		go = true;
	}
	ready.notify_all();
	for (auto &worker : workers)
		worker.join();
	CHECK(sum == 10);
	auto answer = std::async(std::launch::async, [] { return 6 * 7; });
	CHECK(answer.get() == 42);
	std::atomic<int> waited = 0;
	std::thread waker([&] {
		waited = 1;
		waited.notify_one();
	});
	waited.wait(0);
	waker.join();
	CHECK(waited == 1);
	std::shared_mutex shared;
	{
		const std::shared_lock first(shared);
		CHECK(shared.try_lock_shared() && !shared.try_lock());
		shared.unlock_shared();
	}
	std::once_flag once;
	int calls = 0;
	for (int round = 0; round < 3; ++round)
		std::call_once(once, [&] { ++calls; });
	CHECK(calls == 1);
	std::unique_lock held(lock);
	CHECK(ready.wait_for(held, std::chrono::milliseconds(20)) == std::cv_status::timeout);
	return 0;
}

static int files()
{
	namespace fs = std::filesystem;
	const fs::path folder = fs::temp_directory_path() / "raven-cxx-library";
	fs::remove_all(folder);
	CHECK(fs::create_directories(folder / "inner"));
	{
		std::ofstream out(folder / "inner" / "file.txt");
		out << "one\ntwo\n";
	}
	std::ifstream in(folder / "inner" / "file.txt");
	std::string line;
	int lines = 0;
	while (std::getline(in, line))
		++lines;
	in.close();
	CHECK(lines == 2 && fs::file_size(folder / "inner" / "file.txt") == 10);
	int entries = 0;
	for (const auto &entry : fs::recursive_directory_iterator(folder))
		entries += entry.exists();
	CHECK(entries == 2);
	fs::rename(folder / "inner" / "file.txt", folder / "moved.txt");
	CHECK(fs::exists(folder / "moved.txt") && !fs::exists(folder / "inner" / "file.txt"));
	const auto age = fs::file_time_type::clock::now() - fs::last_write_time(folder / "moved.txt");
	CHECK(age < std::chrono::hours(1) && age > -std::chrono::hours(1));
	CHECK(fs::remove_all(folder) == 3);
	std::error_code error;
	(void)fs::file_size(folder, error);
	CHECK(error);
	return 0;
}

static int rest()
{
	std::pmr::monotonic_buffer_resource pool;
	std::pmr::vector<std::pmr::string> names(&pool);
	names.emplace_back("a name long enough to need memory of its own");
	CHECK(names.front().get_allocator().resource() == &pool);
	CHECK(std::abs(std::riemann_zeta(2.0) - 1.6449340668482264) < 1e-12);
	CHECK(std::random_device{}() != std::random_device{}() || std::random_device{}() != std::random_device{}());
	const auto start = std::chrono::steady_clock::now();
	std::this_thread::sleep_for(std::chrono::milliseconds(15));
	CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(14));
	std::map<std::string, int> counts;
	std::istringstream words("b a b c b");
	for (std::string word; words >> word;)
		++counts[word];
	CHECK(counts.size() == 3 && counts["b"] == 3);
	return 0;
}

int main()
{
	for (const auto part : {text, exceptions, threads, files, rest})
		if (const int failed = part())
			return failed;
	std::cout << "C++ library ok after " << check << " checks" << std::endl;
	return 0;
}
