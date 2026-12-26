// C++ exceptions as the Microsoft compiler emits them, against the system msvcrt.dll: a catch by reference, a catch by value through the
// copy constructor, a rethrow caught in the same function and in the caller, catch(...), a new exception thrown from a catch block, the
// destructors of the locals the exceptions leave, try blocks within catch blocks, and many rethrows in a row. Built for both widths; the
// entry returns the number of the first check that failed.

// The table every type descriptor points to, which a program links statically as the Microsoft libraries do.
extern "C" const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = {nullptr};

static int guards, destroyed;

struct Failure {
	int value;
	explicit Failure(int value) : value(value) {}
	Failure(const Failure &other) : value(other.value + 100) {}
	~Failure() { ++destroyed; }
};

struct Guard {
	~Guard() { ++guards; }
};

__declspec(noinline) void thrower(int value)
{
	Guard guard;
	if (value)
		throw Failure(value);
}

__declspec(noinline) int by_reference()
{
	try {
		thrower(7);
	} catch (Failure &failure) {
		return failure.value;
	}
	return -1;
}

__declspec(noinline) int by_value()
{
	try {
		thrower(3);
	} catch (int) {
		return -1;
	} catch (Failure failure) {
		return failure.value;
	}
	return -2;
}

__declspec(noinline) int rethrown()
{
	try {
		try {
			thrower(1);
		} catch (Failure &) {
			throw;
		}
	} catch (Failure &failure) {
		return failure.value;
	}
	return -1;
}

__declspec(noinline) int anything()
{
	try {
		throw 42;
	} catch (...) {
		return 5;
	}
	return -1;
}

__declspec(noinline) void passes_on()
{
	Guard guard;
	try {
		thrower(9);
	} catch (Failure &) {
		throw;
	}
}

__declspec(noinline) int caller_catches()
{
	try {
		passes_on();
	} catch (Failure &failure) {
		return failure.value;
	}
	return -1;
}

__declspec(noinline) int replaced()
{
	try {
		try {
			thrower(2);
		} catch (Failure &) {
			throw 17;
		}
	} catch (int value) {
		return value;
	}
	return -1;
}

// The object outlives a rethrow that the same catch block takes back, and what the block built before stays.
__declspec(noinline) int taken_back()
{
	const int before = destroyed, left = guards;
	int seen = -1;
	try {
		thrower(4);
	} catch (Failure &outer) {
		Guard guard;
		try {
			throw;
		} catch (int) {
			return -2;
		} catch (Failure &inner) {
			seen = inner.value;
		}
		if (destroyed != before || guards != left + 1 || outer.value != 4)
			return -3;
	}
	return destroyed == before + 1 && guards == left + 2 ? seen : -4;
}

__declspec(noinline) int within()
{
	const int before = destroyed;
	int seen = 0;
	try {
		thrower(5);
	} catch (Failure &outer) {
		try {
			thrower(6);
		} catch (Failure &inner) {
			seen = inner.value * 10;
		}
		if (destroyed != before + 1)
			return -1;
		seen += outer.value;
	}
	return destroyed == before + 2 ? seen : -2;
}

// An exception that leaves both catch blocks takes theirs along.
__declspec(noinline) int leaves_both()
{
	const int before = destroyed, left = guards;
	try {
		try {
			thrower(1);
		} catch (Failure &) {
			Guard guard;
			try {
				thrower(2);
			} catch (Failure &) {
				throw 23;
			}
		}
	} catch (int value) {
		return destroyed == before + 2 && guards == left + 3 ? value : -1;
	}
	return -2;
}

extern "C" int raven_entry()
{
	if (by_reference() != 7)
		return 1;
	if (by_value() != 103)
		return 2;
	if (rethrown() != 1)
		return 3;
	if (anything() != 5)
		return 4;
	if (caller_catches() != 9)
		return 5;
	if (replaced() != 17)
		return 6;
	// One guard in each call that threw, and the one of passes_on, which the rethrow left.
	if (guards != 6)
		return 7;
	// Each object once, and the copy that the catch by value made.
	if (destroyed != 6)
		return 8;
	// A rethrow caught outside the catch it left gives back what the exception took, as the .NET runtime rethrows by the thousand.
	for (int round = 0; round < 1000; ++round)
		if (rethrown() != 1 || caller_catches() != 9)
			return 9;
	for (int round = 0; round < 100; ++round) {
		if (taken_back() != 4)
			return 10;
		if (within() != 65)
			return 11;
		if (leaves_both() != 23)
			return 12;
	}
	return 0;
}
