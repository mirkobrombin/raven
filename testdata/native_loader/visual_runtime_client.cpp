// The runtime libraries of Visual C++ for a program that brings none of them: each loads and has the names of its time, std::exception and
// its members work, an exception kept in a pointer is thrown again after its catch block is over, and, for 64-bit programs, a function whose
// exception tables are the packed ones of Visual C++ 2019 catches what it should and destroys its locals. Built for both widths; the entry
// returns the number of the first check that failed.
extern "C" {
__declspec(dllimport) void *__stdcall LoadLibraryA(const char *);
__declspec(dllimport) void *__stdcall GetProcAddress(void *, const char *);
__declspec(dllimport) int __stdcall lstrcmpA(const char *, const char *);
// The table every type descriptor points to, which a program links statically as the Microsoft libraries do.
extern const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = {nullptr};
}

#ifdef _WIN64
#define NAME(name32, name64) name64
#define THISCALL
#else
#define NAME(name32, name64) name32
#define THISCALL __thiscall
#endif
#define CHECK(condition) do { ++check; if (!(condition)) return check; } while (0)

static int copied, destroyed;

struct Failure {
	int value;
	explicit Failure(int value) : value(value) {}
	Failure(const Failure &other) : value(other.value) { ++copied; }
	~Failure() { ++destroyed; }
};

struct Exception {
	const void *const *table;
	const char *message;
	int owned;
};
struct Pointer {
	void *kept, *unused;
};

__declspec(noinline) static void thrower(int value)
{
	if (value < 0)
		throw char(value);
	if (value > 1000)
		throw Failure(value);
	throw value;
}

static void (__cdecl *rethrow)(const Pointer *);

__declspec(noinline) static int thrown_again(const Pointer *pointer)
{
	try {
		rethrow(pointer);
	} catch (const Failure &failure) {
		return failure.value;
	}
	return -1;
}

static int told;
static void __cdecl invalid(const wchar_t *, const wchar_t *, const wchar_t *, unsigned line, __SIZE_TYPE__) { told = int(line); }

#ifdef _WIN64
extern "C" {
void *packed_handler;
int packed_guards;
int packed(void (*body)(int), int value);
}
