/* Direct3D 11 workload shaped like a game's frame, for measuring the frame rate in seconds instead of starting a real game. Each frame
 * a pool of worker threads is woken with a semaphore and reports back with another, as a job system does; the render thread polls the
 * keyboard with GetAsyncKeyState, then draws DRAWS textured quads, each with a constant buffer mapped with WRITE_DISCARD, a texture out
 * of TEXTURES and a viewport of its own, and presents without waiting for the display. After WARM frames the program times FRAMES
 * frames with the performance counter and writes "frames microseconds draws workers" to C:\game_load.txt; a failure writes
 * "FAIL step hresult" there and exits with 1. */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include "tex_shaders.h"

#define WIDE 1280
#define HIGH 720
#define WARM 60
#define FRAMES 600
#define DRAWS 400
#define TEXTURES 8
#define WORKERS 6
#define COLUMNS 20

struct vertex { float x, y, z; float u, v; };

static HANDLE start_work, work_done;
static volatile LONG stopping;
static volatile LONG checksum;

static void write_text(const wchar_t *path, const char *text)
{
	HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD n;
	WriteFile(f, text, lstrlenA(text), &n, NULL);
	CloseHandle(f);
}

static void fail(const char *step, HRESULT hr)
{
	char text[96];
	wsprintfA(text, "FAIL %s %08lx", step, (unsigned long)hr);
	write_text(L"C:\\game_load.txt", text);
	ExitProcess(1);
}

#define CHECK(step, call) do { HRESULT checked = (call); if (FAILED(checked)) fail(step, checked); } while (0)

/* A worker waits for the frame's start, does a little arithmetic as a job would, and reports that it is done. */
static DWORD WINAPI worker(void *parameter)
{
	unsigned seed = (unsigned)(ULONG_PTR)parameter;
	for (;;) {
		WaitForSingleObject(start_work, INFINITE);
		if (stopping)
			return 0;
		for (int round = 0; round < 2000; ++round)
			seed = seed * 1103515245u + 12345u;
		InterlockedAdd(&checksum, (LONG)(seed >> 16));
		ReleaseSemaphore(work_done, 1, NULL);
	}
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_DESTROY) {
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

void __stdcall entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW class_info = {sizeof class_info, 0, procedure, 0, 0, instance, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, L"RavenGameLoad", NULL};
	RegisterClassExW(&class_info);
	RECT frame = {0, 0, WIDE, HIGH};
	AdjustWindowRect(&frame, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
	HWND window = CreateWindowExW(0, L"RavenGameLoad", L"Direct3D 11 game load", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
		frame.right - frame.left, frame.bottom - frame.top, NULL, NULL, instance, NULL);
	if (!window)
		fail("window", 0);
	ShowWindow(window, SW_SHOW);
	UpdateWindow(window);
	pump();

	DXGI_SWAP_CHAIN_DESC description = {{WIDE, HIGH, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED, DXGI_MODE_SCALING_UNSPECIFIED},
		{1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, window, TRUE, DXGI_SWAP_EFFECT_DISCARD, 0};
	IDXGISwapChain *swap = NULL;
	ID3D11Device *device = NULL;
	ID3D11DeviceContext *context = NULL;
	D3D_FEATURE_LEVEL level = 0;
	CHECK("device and swap chain", D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
		&description, &swap, &device, &level, &context));
	ID3D11Texture2D *back = NULL;
	CHECK("back buffer", IDXGISwapChain_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&back));
	ID3D11RenderTargetView *target = NULL;
	CHECK("render target view", ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &target));

	/* Textures of 64 by 64 texels, each a checkerboard of its own colour. */
	static unsigned char texels[64 * 64 * 4];
	ID3D11ShaderResourceView *views[TEXTURES];
	for (int index = 0; index < TEXTURES; ++index) {
		for (int texel = 0; texel < 64 * 64; ++texel) {
			const int light = ((texel / 64 / 8 + texel % 64 / 8) & 1) == 0;
			texels[texel * 4] = (unsigned char)(light ? 255 : 40 * index);
			texels[texel * 4 + 1] = (unsigned char)(light ? 32 * index : 64);
			texels[texel * 4 + 2] = (unsigned char)(light ? 128 : 255 - 30 * index);
			texels[texel * 4 + 3] = 255;
		}
		D3D11_TEXTURE2D_DESC texture_desc = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
		D3D11_SUBRESOURCE_DATA texture_data = {texels, 64 * 4, 0};
		ID3D11Texture2D *texture = NULL;
		CHECK("texture", ID3D11Device_CreateTexture2D(device, &texture_desc, &texture_data, &texture));
		CHECK("texture view", ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource *)texture, NULL, &views[index]));
	}
	D3D11_SAMPLER_DESC sampler_desc = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP,
		0, 1, D3D11_COMPARISON_NEVER, {0, 0, 0, 0}, 0, D3D11_FLOAT32_MAX};
	ID3D11SamplerState *sampler = NULL;
	CHECK("sampler", ID3D11Device_CreateSamplerState(device, &sampler_desc, &sampler));
	D3D11_BUFFER_DESC constants_desc = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
	ID3D11Buffer *constants = NULL;
	CHECK("constant buffer", ID3D11Device_CreateBuffer(device, &constants_desc, NULL, &constants));
	const struct vertex vertices[6] = {{-1, -1, 0.5f, 0, 1}, {-1, 1, 0.5f, 0, 0}, {1, 1, 0.5f, 1, 0}, {-1, -1, 0.5f, 0, 1}, {1, 1, 0.5f, 1, 0},
		{1, -1, 0.5f, 1, 1}};
	D3D11_BUFFER_DESC vertices_desc = {sizeof vertices, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
	D3D11_SUBRESOURCE_DATA vertices_data = {vertices, 0, 0};
	ID3D11Buffer *quad = NULL;
	CHECK("vertex buffer", ID3D11Device_CreateBuffer(device, &vertices_desc, &vertices_data, &quad));
	ID3D11VertexShader *vs = NULL;
	ID3D11PixelShader *ps = NULL;
	CHECK("vertex shader", ID3D11Device_CreateVertexShader(device, tex_vs, sizeof(tex_vs), NULL, &vs));
	CHECK("pixel shader", ID3D11Device_CreatePixelShader(device, tex_ps, sizeof(tex_ps), NULL, &ps));
	D3D11_INPUT_ELEMENT_DESC elements[] = {
		{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
		{"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
	};
	ID3D11InputLayout *layout = NULL;
	CHECK("layout", ID3D11Device_CreateInputLayout(device, elements, 2, tex_vs, sizeof(tex_vs), &layout));

	start_work = CreateSemaphoreW(NULL, 0, WORKERS, NULL);
	work_done = CreateSemaphoreW(NULL, 0, WORKERS, NULL);
	if (!start_work || !work_done)
		fail("semaphores", HRESULT_FROM_WIN32(GetLastError()));
	HANDLE workers[WORKERS];
	for (int index = 0; index < WORKERS; ++index)
		if (!(workers[index] = CreateThread(NULL, 0, worker, (void *)(ULONG_PTR)(index + 1), 0, NULL)))
			fail("worker", HRESULT_FROM_WIN32(GetLastError()));

