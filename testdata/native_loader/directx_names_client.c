/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the DirectX redistributables installed by version: XAudio2 2.0 to 2.7 through COM, with the methods and structures each had, their
 * effects, XAPOFX and X3DAudio, and the shader compilers, whose reflection tells no minimum precision. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <mmreg.h>
#include <d3dcommon.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)
/* A method by its place, its argument types and its arguments. */
#define METHOD(object, place, result, types, ...) ((result (WINAPI *) types)(*(void ***)(object))[place])(object, ##__VA_ARGS__)

static int checks;
static volatile LONG passes, started, stopped, loops;
static HANDLE ended;

/* ---- XAudio2 ---- */

enum { DEVICE_COUNT = 3, DEVICE_DETAILS, INITIALIZE, SOURCE = 8, SUBMIX, MASTERING, PERFORMANCE = 14 };

typedef struct {
	const WCHAR *clsid, *meter, *reverb;
	UINT version;
} audio;

typedef struct {
	WCHAR id[256], name[256];
	UINT role;
	WAVEFORMATEXTENSIBLE format;
} device_details;

typedef struct {
	UINT flags, channels, rate, guard;
} voice_details;

/* XAudio2 packs its structures. */
#pragma pack(push, 1)
typedef struct {
	UINT32 flags, bytes;
	const BYTE *data;
	UINT32 play_begin, play_length, loop_begin, loop_length, loop_count;
	void *context;
} buffer;

typedef struct {
	void *context;
	UINT32 queued;
	UINT64 played;
} state;
#pragma pack(pop)

static void WINAPI pass_counted(void *self, UINT32 bytes) { InterlockedIncrement(&passes); }
static void WINAPI pass_plain(void *self) { InterlockedIncrement(&passes); }
static void WINAPI pass_end(void *self) {}
static void WINAPI stream_end(void *self) { SetEvent(ended); }
static void WINAPI buffer_start(void *self, void *context) { InterlockedIncrement(&started); }
static void WINAPI buffer_end(void *self, void *context) { InterlockedIncrement(&stopped); }
static void WINAPI loop_end(void *self, void *context) { InterlockedIncrement(&loops); }
static void WINAPI voice_error(void *self, void *context, HRESULT error) {}
static void *counted_table[] = {pass_counted, pass_end, stream_end, buffer_start, buffer_end, loop_end, voice_error};
static void *plain_table[] = {pass_plain, pass_end, stream_end, buffer_start, buffer_end, loop_end, voice_error};

static HRESULT create(const WCHAR *text, REFIID iid, void **out)
{
	CLSID clsid;
	CLSIDFromString(text, &clsid);
	return CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, iid, out);
}

static float samples[480 * 2];

static int play(const audio *one)
{
	static const GUID iid = {0x8bcf1f58, 0x9fe7, 0x4583, {0x8a, 0xc6, 0xe2, 0xad, 0xc4, 0x65, 0xc8, 0xbb}};
	static device_details device;
	const WAVEFORMATEX format = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
	/* After 2.3 there are two more methods before the volume, and one more at the end. */
	const UINT more = one->version >= 4 ? 2 : 0;
	const UINT destroy = 16 + more, start = destroy + 1, submit = start + 2, exit_loop = submit + 3, get_state = exit_loop + 1;
	void *callback = one->version ? counted_table : plain_table;
	void *engine, *master, *submix, *source;
	struct __attribute__((packed)) { UINT flags; void *voice; } sent;
	struct __attribute__((packed)) { UINT count; void *list; } sends = {1, one->version >= 4 ? (void *)&sent : (void *)&submix};
	voice_details details = {.guard = 0x5a5a5a5a};
	float volume = 0;
	state now = {0};
	/* Without end, said as each version says it, until the loop is left. */
	buffer whole = {0x40, sizeof samples, (const BYTE *)samples, 0, 0, 0, 0, one->version ? 255 : ~0u, &sent};
	UINT count = 0;
	ULONGLONG since;
	passes = started = stopped = loops = 0;
	CHECK(!create(one->clsid, &iid, &engine));
	CHECK(!METHOD(engine, DEVICE_COUNT, HRESULT, (void *, UINT *), &count));
	if (count) {
		CHECK(!METHOD(engine, DEVICE_DETAILS, HRESULT, (void *, UINT, device_details *), 0, &device) && *device.id && device.format.Format.nChannels);
		CHECK(FAILED(METHOD(engine, DEVICE_DETAILS, HRESULT, (void *, UINT, device_details *), count, &device)));
	}
	CHECK(!METHOD(engine, INITIALIZE, HRESULT, (void *, UINT, UINT), 0, ~0u));
	CHECK(!METHOD(engine, MASTERING, HRESULT, (void *, void **, UINT, UINT, UINT, UINT, void *), &master, 2, 48000, 0, 0, NULL));
	CHECK(!METHOD(engine, SUBMIX, HRESULT, (void *, void **, UINT, UINT, UINT, UINT, void *, void *), &submix, 2, 48000, 0, 1, NULL, NULL));
	sent.flags = 0;
	sent.voice = submix;
	CHECK(!METHOD(engine, SOURCE, HRESULT, (void *, void **, const void *, UINT, float, void *, void *, void *), &source, &format, 0, 2.0f, &callback, &sends, NULL));
	METHOD(source, 0, void, (void *, voice_details *), &details);
	CHECK(details.channels == 2 && details.rate == 48000 && details.guard == 0x5a5a5a5a);
	CHECK(!METHOD(source, 10 + more, HRESULT, (void *, float, UINT), 0.25f, 0));
	METHOD(source, 11 + more, void, (void *, float *), &volume);
	CHECK(volume == 0.25f);
	CHECK(!METHOD(source, 1, HRESULT, (void *, void *), &sends));
	CHECK(!METHOD(source, submit, HRESULT, (void *, const buffer *, void *), &whole, NULL));
	CHECK(!METHOD(source, start, HRESULT, (void *, UINT, UINT), 0, 0));
	for (since = GetTickCount64(); loops < 3 && GetTickCount64() - since < 10000;)
		Sleep(5);
	CHECK(loops >= 3 && passes >= 3 && started == 1 && !stopped);
	METHOD(source, get_state, void, (void *, state *), &now);
	CHECK(now.queued == 1 && now.context == &sent && now.played);
	CHECK(!METHOD(source, exit_loop, HRESULT, (void *, UINT), 0) && !WaitForSingleObject(ended, 10000));
	METHOD(source, destroy, void, (void *));
	METHOD(submix, destroy, void, (void *));
	METHOD(master, destroy, void, (void *));
	CHECK(!METHOD(engine, 2, ULONG, (void *)));
	return 0;
}

/* The reverb's parameters up to 2.7: no delay for the side channels, no switch for the late field. */
#pragma pack(push, 1)
typedef struct {
	float wet_dry_mix;
	UINT32 reflections_delay;
	BYTE reverb_delay, rear_delay, positions[2], matrix[2], diffusions[2], equaliser[4];
	float values[8];
} older_reverb;
#pragma pack(pop)

static int effects(const audio *one)
{
	static const GUID xapo = {0xa90bc001, 0xe897, 0xe897, {0x55, 0xe4, 0x9e, 0x47, 0x00, 0x00, 0x00, 0x00}};
	static const GUID parameters = {0xa90bc001, 0xe897, 0xe897, {0x55, 0xe4, 0x9e, 0x47, 0x00, 0x00, 0x00, 0x01}};
	static const GUID echo = {0xa90bc001, 0xe897, 0xe897, {0x74, 0x39, 0x43, 0x55, 0x00, 0x00, 0x00, 0x03}};
	HRESULT (__cdecl *make)(REFCLSID, IUnknown **) = (void *)GetProcAddress(LoadLibraryW(L"xapofx1_5.dll"), "CreateFX");
	older_reverb given = {0}, read = {0};
	float delay[3] = {0};
	IUnknown *made;
	void *settings;
	CHECK(!create(one->meter, &xapo, (void **)&made) && !IUnknown_Release(made));
	CHECK(!create(one->reverb, &parameters, &settings));
	METHOD(settings, 4, void, (void *, void *, UINT), &given, sizeof given);
	CHECK(sizeof given == 52 && given.wet_dry_mix == 100 && given.positions[0] == 6 && given.matrix[1] == 27 && given.values[7] == 100);
	given.matrix[1] = 9;
	given.values[7] = 40;
	METHOD(settings, 3, void, (void *, const void *, UINT), &given, sizeof given);
	METHOD(settings, 4, void, (void *, void *, UINT), &read, sizeof read);
	CHECK(read.matrix[1] == 9 && read.values[7] == 40 && read.reverb_delay == given.reverb_delay);
	METHOD(settings, 2, ULONG, (void *));
	CHECK(make && !make(&echo, &made) && !IUnknown_QueryInterface(made, &parameters, &settings));
	METHOD(settings, 4, void, (void *, void *, UINT), delay, sizeof delay);
	CHECK(delay[2] == 500);
	METHOD(settings, 2, ULONG, (void *));
	IUnknown_Release(made);
	return 0;
}

/* ---- X3DAudio ---- */

static int positions(void)
{
	HMODULE const first = LoadLibraryW(L"x3daudio1_1.dll"), last = LoadLibraryW(L"x3daudio1_7.dll");
	/* The first versions' functions took their arguments off the stack, which their names say in 32-bit programs. */
	void (WINAPI *older)(UINT32, float, BYTE *) = (void *)GetProcAddress(first, sizeof(void *) == 4 ? "_X3DAudioInitialize@12" : "X3DAudioInitialize");
	void (__cdecl *newer)(UINT32, float, BYTE *) = (void *)GetProcAddress(last, "X3DAudioInitialize");
	BYTE one[20] = {0}, other[20] = {0};
	int index;
	CHECK(older && newer && GetProcAddress(last, "X3DAudioCalculate"));
	older(3, 343.5f, one);
	newer(3, 343.5f, other);
	CHECK(*(UINT32 *)one == 3);
	for (index = 0; index < 20; ++index)
		CHECK(one[index] == other[index]);
	return 0;
}

/* ---- the shader compilers ---- */

typedef HRESULT (WINAPI *compile_function)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);

static int compilers(void)
{
	static const char shader[] = "float4 main(float4 at : POSITION, float2 way : TEXCOORD0) : SV_Position { return at + way.xyxy; }";
	static const GUID reflection = {0x0a233719, 0x3960, 0x4578, {0x9d, 0x7c, 0x20, 0x3b, 0x8b, 0x1d, 0x9c, 0xc1}};
	HMODULE const last = LoadLibraryW(L"d3dcompiler_43.dll"), first = LoadLibraryW(L"d3dcompiler_33.dll");
	const compile_function compile = (void *)GetProcAddress(last, "D3DCompile"), older = (void *)GetProcAddress(first, "D3DCompileFromMemory");
	HRESULT (WINAPI *reflect)(const void *, SIZE_T, REFIID, void **) = (void *)GetProcAddress(last, "D3DReflect");
	struct { const char *name; UINT index, place, system, type; BYTE mask, read; UINT stream, guard; } input = {.guard = 0x5a5a5a5a};
	ID3DBlob *code;
	void *seen;
	CHECK(compile && older && reflect);
	CHECK(!older(shader, sizeof shader - 1, NULL, NULL, NULL, "main", "vs_4_0", 0, 0, &code, NULL) && code);
	ID3D10Blob_Release(code);
	CHECK(!compile(shader, sizeof shader - 1, NULL, NULL, NULL, "main", "vs_4_0", 0, 0, &code, NULL) && code);
	CHECK(!reflect(ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), &reflection, &seen));
	CHECK(!METHOD(seen, 7, HRESULT, (void *, UINT, void *), 1, &input));
	CHECK(!lstrcmpA(input.name, "TEXCOORD") && input.mask == 3 && input.guard == 0x5a5a5a5a);
	METHOD(seen, 2, ULONG, (void *));
	ID3D10Blob_Release(code);
	return 0;
}

static int run(void)
{
	static const audio versions[] = {
		{L"{fac23f48-31f5-45a8-b49b-5225d61401aa}", L"{c0c56f46-29b1-44e9-9939-a32ce86867e2}", L"{6f6ea3a9-2cf5-41cf-91c1-2170b1540063}", 0},
		{L"{4c5e637a-16c7-4de3-9c46-5ed22181962d}", L"{e180344b-ac83-4483-959e-18a5c56a5e19}", L"{9cab402c-1d37-44b4-886d-fa4f36170a4c}", 3},
		{L"{5a508685-a254-4fba-9b82-9a24b00306af}", L"{cac1105f-619b-4d04-831a-44e1cbf12d57}", L"{6a93130e-1d53-41d1-a9cf-e758800bb179}", 7},
	};
	int index, failed;
	ended = CreateEventW(NULL, FALSE, FALSE, NULL);
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	for (index = 0; index < (int)ARRAYSIZE(versions); ++index)
		if ((failed = play(&versions[index])) || (failed = effects(&versions[index])))
			return failed;
	if ((failed = positions()) || (failed = compilers()))
		return failed;
	return 0;
}

int raven_entry(void)
{
	char said[64];
	DWORD written;
	const int failed = run();
	wsprintfA(said, failed ? "FAIL at line %d\n" : "%d checks passed\n", failed ? failed : checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), said, (DWORD)lstrlenA(said), &written, NULL);
	ExitProcess(failed != 0);
}
