#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* The functions of <complex.h> in ucrtbase.dll, which DaVinci Resolve imports, in double and single precision. The answers are those of
 * another library for z = 0.75 - 1.25i. The exit code names the first check that failed: 10 and up in double precision, 40 and up in
 * single precision; 100 and up names a function that is missing. */

typedef struct { double real, imaginary; } complex_double;
typedef struct { float real, imaginary; } complex_float;

static const struct { const char *name, *narrow; double real, imaginary; } answers[] = {
	{"csqrt", "csqrtf", 1.050651696260784, -0.594868882070379}, {"clog", "clogf", 0.3768859011881901, -1.0303768265243125},
	{"clog10", "clog10f", 0.16367946719316517, -0.44748697004049304}, {"cexp", "cexpf", 0.6675374464291316, -2.009000454940949},
	{"csin", "csinf", 1.2872229100264918, -1.1721063598927026}, {"ccos", "ccosf", 1.381738730634259, 1.0919301355539746},
	{"ctan", "ctanf", 0.16080778591620645, -0.9753632850312357}, {"casin", "casinf", 0.45327617763879396, -1.132393631605308},
	{"cacos", "cacosf", 1.1175201491561026, 1.132393631605308}, {"catan", "catanf", 1.1071487177940904, -0.5493061443340549},
	{"csinh", "csinhf", 0.2592948545511628, -1.2286345240950955}, {"ccosh", "ccoshf", 0.40824259187796885, -0.7803659308458533},
	{"ctanh", "ctanhf", 1.3726075705337832, -0.38579595260975064}, {"casinh", "casinhf", 1.0317185344477804, -0.9117382909684876},
	{"cacosh", "cacoshf", 1.132393631605308, -1.1175201491561026}, {"catanh", "catanhf", 0.2614921387956719, -0.9968251264639186},
	{"conj", "conjf", 0.75, 1.25}, {"cproj", "cprojf", 0.75, -1.25}};

static int near_to(double value, double expected, double by)
{
	const double off = value - expected;
	return off < by && off > -by;
}

int raven_entry(void)
{
	const HMODULE crt = LoadLibraryA("ucrtbase.dll");
	const complex_double z = {0.75, -1.25}, power = {-0.5, 0.25};
	const complex_float narrow = {0.75f, -1.25f}, narrow_power = {-0.5f, 0.25f};
	if (!crt)
		return 1;
	for (int at = 0; at < (int)ARRAYSIZE(answers); ++at) {
		complex_double (__cdecl *const wide_call)(complex_double) = (void *)GetProcAddress(crt, answers[at].name);
		complex_float (__cdecl *const narrow_call)(complex_float) = (void *)GetProcAddress(crt, answers[at].narrow);
		if (!wide_call || !narrow_call)
			return 100 + at;
		const complex_double value = wide_call(z);
		if (!near_to(value.real, answers[at].real, 1e-12) || !near_to(value.imaginary, answers[at].imaginary, 1e-12))
			return 10 + at;
		const complex_float single = narrow_call(narrow);
		if (!near_to(single.real, answers[at].real, 1e-6) || !near_to(single.imaginary, answers[at].imaginary, 1e-6))
			return 40 + at;
	}
	double (__cdecl *const size)(complex_double) = (void *)GetProcAddress(crt, "cabs");
	float (__cdecl *const narrow_size)(complex_float) = (void *)GetProcAddress(crt, "cabsf");
	complex_double (__cdecl *const raised)(complex_double, complex_double) = (void *)GetProcAddress(crt, "cpow");
	complex_float (__cdecl *const product)(complex_float, complex_float) = (void *)GetProcAddress(crt, "_FCmulcc");
	complex_double (__cdecl *const root)(complex_double) = (void *)GetProcAddress(crt, "csqrt");
	if (!size || !narrow_size || !raised || !product)
		return 2;
	if (!near_to(size(z), 1.4577379737113252, 1e-12) || !near_to(narrow_size(narrow), 1.4577379737113252, 1e-6))
		return 3;
	const complex_double both = raised(z, power);
	if (!near_to(both.real, 0.8786955151528482, 1e-12) || !near_to(both.imaginary, 0.6133653649514162, 1e-12))
		return 4;
	const complex_float multiplied = product(narrow, narrow_power);
	if (multiplied.real != -0.0625f || multiplied.imaginary != 0.8125f)
		return 5;
	/* The two sides of the cut along the negative numbers. */
	const complex_double above = {-4, 0.0}, below = {-4, -0.0};
	if (root(above).imaginary != 2 || root(below).imaginary != -2)
		return 6;
	return 0;
}
