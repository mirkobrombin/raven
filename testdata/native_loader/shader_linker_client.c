/* Shader linking through d3dcompiler_47 as a program uses it: a library of two shader model 4 functions loaded as a module, an instance
 * that binds its texture and sampler to other slots, a function linking graph that samples a texture and puts the result over the
 * position, and the linker that makes a pixel shader of it. The exit code names the first check that failed. */
#define INITGUID
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>

#define CALL(object, method, ...) ((object)->lpVtbl->method((object), ##__VA_ARGS__))

/* The MinGW headers lack these two of the Windows SDK's. */
HRESULT WINAPI D3DCreateFunctionLinkingGraph(UINT flags, ID3D11FunctionLinkingGraph **graph);
#define D3D_RETURN_PARAMETER_INDEX (-1)

static int contains(const char *text, SIZE_T size, const char *part)
{
	for (SIZE_T at = 0; at < size; ++at) {
		SIZE_T length = 0;
		while (part[length] && at + length < size && text[at + length] == part[length])
			++length;
		if (!part[length])
			return 1;
	}
	return 0;
}

static BYTE library[2048];
static UINT library_size;

static UINT put(BYTE *out, UINT at, const void *data, UINT size)
{
	for (UINT index = 0; index < size; ++index)
		out[at + index] = ((const BYTE *)data)[index];
	return at + size;
}

static UINT length_of(const char *text)
{
	UINT length = 0;
	while (text[length])
		++length;
	return length;
}

static UINT word(BYTE *out, UINT at, UINT value)
{
	return put(out, at, &value, 4);
}

/* A container of chunks: the magic, a checksum the reader does not check, the version, the size, the offsets, then each chunk. */
static UINT container(BYTE *out, const char *const *tags, BYTE *const *parts, const UINT *sizes, UINT count)
{
	UINT at = 32 + 4 * count;
	for (UINT index = 0; index < at; ++index)
		out[index] = 0;
	put(out, 0, "DXBC", 4);
	word(out, 20, 1);
	word(out, 28, count);
	for (UINT index = 0; index < count; ++index) {
		word(out, 32 + 4 * index, at);
		at = put(out, at, tags[index], 4);
		at = word(out, at, sizes[index]);
		at = put(out, at, parts[index], sizes[index]);
	}
	word(out, 24, at);
	return at;
}

/* LFS0: the count, the offset of the records, then D3D11_PARAMETER_DESC records with offsets of their names. */
static UINT parameters(BYTE *out, const char *const *names, const UINT (*values)[10], UINT count)
{
	UINT at = word(out, word(out, 0, count), 8), text = 8 + 48 * count;
	for (UINT index = 0; index < count; ++index) {
		at = word(out, at, text);
		at = word(out, at, 0);
		for (int value = 0; value < 10; ++value)
			at = word(out, at, values[index][value]);
		text = put(out, text, names[index], length_of(names[index]) + 1);
	}
	return text;
}

/* float4 Sample(float2 uv): texture0.Sample(sampler0, uv). */
static const UINT sample_program[] = {0xfff00040, 25, 0x0300005a, 0x00106000, 0, 0x04001858, 0x00107000, 0, 0x5555, 0x0300005f, 0x00101032,
	0, 0x03000065, 0x001020f2, 0, 0x09000045, 0x001020f2, 0, 0x00101046, 0, 0x00107e46, 0, 0x00106000, 0, 0x0100003e};
/* float4 Over(float4 top, float4 bottom): top + (1 - top.a) * bottom. */
static const UINT over_program[] = {0xfff00040, 31, 0x0300005f, 0x001010f2, 0, 0x0300005f, 0x001010f2, 1, 0x03000065, 0x001020f2, 0,
	0x02000068, 1, 0x08000000, 0x00100012, 0, 0x8010103a, 0x41, 0, 0x00004001, 0x3f800000, 0x09000032, 0x001020f2, 0, 0x00100006, 0,
	0x00101e46, 1, 0x00101e46, 0, 0x0100003e};

static UINT function(BYTE *out, const UINT *program, UINT program_size, const char *const *names, const UINT (*values)[10], UINT count)
{
	static BYTE described[512];
	const char *tags[] = {"LFS0", "SHDR"};
	BYTE *parts[] = {described, (BYTE *)program};
	UINT sizes[] = {parameters(described, names, values, count), program_size};
	return container(out, tags, parts, sizes, 2);
}
