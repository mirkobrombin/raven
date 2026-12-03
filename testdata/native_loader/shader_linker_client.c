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

static void make_library(void)
{
	/* Type, class, rows, columns, interpolation, flags (1 in, 2 out), then the first in and out register and component. */
	static const UINT sample_values[][10] = {{3, 1, 1, 4, 0, 2, -1, -1, 0, 0}, {3, 1, 1, 2, 0, 1, 0, 0, -1, -1}};
	static const UINT over_values[][10] = {{3, 1, 1, 4, 0, 2, -1, -1, 0, 0}, {3, 1, 1, 4, 0, 1, 0, 0, -1, -1}, {3, 1, 1, 4, 0, 1, 1, 0, -1, -1}};
	static const char *const sample_names[] = {"Sample", "uv"}, *const over_names[] = {"Over", "top", "bottom"};
	/* LIBH: a version, the creator and flags, the count and offset of the table, then each function's flags and name. */
	static const UINT header_words[] = {1, 0, 0, 2, 20, 0, 36, 0, 43};
	static BYTE first[512], second[512], header[64];
	UINT at = 0;
	for (UINT index = 0; index < sizeof(header_words) / 4; ++index)
		at = word(header, at, header_words[index]);
	at = put(header, put(header, at, "Sample", 7), "Over", 5);
	const char *tags[] = {"LIBF", "LIBF", "LIBH"};
	BYTE *parts[] = {first, second, header};
	UINT sizes[] = {function(first, sample_program, sizeof(sample_program), sample_names, sample_values, 2),
		function(second, over_program, sizeof(over_program), over_names, over_values, 3), (at + 3) & ~3u};
	library_size = container(library, tags, parts, sizes, 3);
}

static D3D11_PARAMETER_DESC parameter(const char *name, const char *semantic, UINT columns, UINT flags)
{
	D3D11_PARAMETER_DESC made = {name, semantic, D3D_SVT_FLOAT, D3D_SVC_VECTOR, 1, columns, D3D_INTERPOLATION_UNDEFINED, flags, 0, 0, 0, 0};
	return made;
}

int raven_entry(void)
{
	ID3D11Module *module = NULL;
	ID3D11ModuleInstance *instance = NULL, *program = NULL;
	ID3D11FunctionLinkingGraph *graph = NULL, *other = NULL;
	ID3D11LinkingNode *inputs = NULL, *outputs = NULL, *sample = NULL, *over = NULL, *stranger = NULL;
	ID3D11Linker *linker = NULL, *empty = NULL;
	ID3DBlob *shader = NULL, *errors = NULL, *text = NULL;
	make_library();
	if (SUCCEEDED(D3DLoadModule(sample_program, sizeof(sample_program), &module)) || module)
		return 1;
	if (FAILED(D3DLoadModule(library, library_size, &module)) || !module)
		return 2;
	if (FAILED(CALL(module, CreateInstance, "", &instance)) || FAILED(CALL(instance, BindResource, 0, 3, 1)) ||
		FAILED(CALL(instance, BindSampler, 0, 1, 1)))
		return 3;

	D3D11_PARAMETER_DESC in[] = {parameter("position", "SV_Position", 4, D3D_PF_IN), parameter("uv", "TEXCOORD0", 2, D3D_PF_IN)};
	D3D11_PARAMETER_DESC out[] = {parameter("color", "SV_Target", 4, D3D_PF_OUT)};
	if (FAILED(D3DCreateFunctionLinkingGraph(0, &graph)) || FAILED(CALL(graph, SetInputSignature, in, 2, &inputs)) ||
		FAILED(CALL(graph, SetOutputSignature, out, 1, &outputs)))
		return 4;
	if (FAILED(CALL(graph, CallFunction, "", module, "Sample", &sample)) || FAILED(CALL(graph, CallFunction, "", module, "Over", &over)))
		return 5;
	if (FAILED(CALL(graph, PassValue, inputs, 1, sample, 0)) || FAILED(CALL(graph, PassValue, sample, D3D_RETURN_PARAMETER_INDEX, over, 0)) ||
		FAILED(CALL(graph, PassValue, inputs, 0, over, 1)) ||
		FAILED(CALL(graph, PassValueWithSwizzle, over, D3D_RETURN_PARAMETER_INDEX, "xyzw", outputs, 0, "xyzw")))
		return 6;
	if (SUCCEEDED(CALL(graph, SetInputSignature, in, 2, &stranger)) || FAILED(CALL(graph, GetLastError, &errors)) || !errors ||
		!contains(CALL(errors, GetBufferPointer), CALL(errors, GetBufferSize), "set once"))
		return 7;
	CALL(errors, Release);
	errors = NULL;
	if (FAILED(D3DCreateFunctionLinkingGraph(0, &other)) || FAILED(CALL(other, SetInputSignature, in, 2, &stranger)) ||
		SUCCEEDED(CALL(graph, PassValue, stranger, 0, over, 1)))
		return 8;
	if (FAILED(CALL(graph, CreateModuleInstance, &program, NULL)) || !program)
		return 9;

	if (FAILED(D3DCreateLinker(&empty)) || SUCCEEDED(CALL(empty, Link, program, "main", "ps_4_0", 0, &shader, &errors)) || shader || !errors ||
		!contains(CALL(errors, GetBufferPointer), CALL(errors, GetBufferSize), "the function Sample"))
		return 10;
	CALL(errors, Release);
	errors = NULL;
	if (FAILED(D3DCreateLinker(&linker)) || FAILED(CALL(linker, UseLibrary, instance)) ||
		FAILED(CALL(linker, Link, program, "main", "ps_4_0", 0, &shader, &errors)) || !shader)
		return 11;
	if (FAILED(D3DDisassemble(CALL(shader, GetBufferPointer), CALL(shader, GetBufferSize), 0, NULL, &text)) || !text)
		return 12;
	const char *listing = CALL(text, GetBufferPointer);
	const SIZE_T length = CALL(text, GetBufferSize);
	if (!contains(listing, length, "t3") || !contains(listing, length, "dcl_sampler s1") ||
		!contains(listing, length, "sample r1.xyzw, r0.xyxx, t3.xyzw, s1") || !contains(listing, length, "mov o0.xyzw"))
		return 13;
	ID3DBlob *refused = NULL;
	if (SUCCEEDED(CALL(linker, Link, program, "main", "ps_2_0", 0, &refused, NULL)) || refused)
		return 14;

	CALL(text, Release);
	CALL(shader, Release);
	CALL(linker, Release);
	CALL(empty, Release);
	CALL(program, Release);
	CALL(stranger, Release);
	CALL(other, Release);
	CALL(over, Release);
	CALL(sample, Release);
	CALL(outputs, Release);
	CALL(inputs, Release);
	CALL(graph, Release);
	CALL(instance, Release);
	CALL(module, Release);
	return 0;
}
