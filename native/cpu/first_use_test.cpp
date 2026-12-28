#include <dlfcn.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <iostream>
#include <stdexcept>

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static bool loaded()
{
	void *const library = ::dlopen("libfreetype.so.6", RTLD_LAZY | RTLD_NOLOAD);
	return library && !::dlclose(library);
}

int main()
{
	try {
		check(!loaded(), "FreeType was loaded before anything called it");
		// The first call brings the library, and its arguments and answer go through.
		check(FT_MulDiv(6, 35, 10) == 21, "the first call lost its arguments or its answer");
		check(loaded(), "a call did not load the library");
		check(FT_MulDiv(6, 35, 10) == 21, "the second call differs from the first");
		FT_Library library = nullptr;
		check(!FT_Init_FreeType(&library) && library, "FreeType did not start");
		int major = 0, minor = 0, patch = 0;
		FT_Library_Version(library, &major, &minor, &patch);
		check(major == FREETYPE_MAJOR, "FreeType's version differs from its header's");
		check(!FT_Done_FreeType(library), "FreeType did not stop");
		std::cout << "a library was loaded at its first call\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}
