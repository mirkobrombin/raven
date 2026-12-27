/* The frame of testdata/d3d11/game_load.c in Direct3D 9's fixed function pipeline: a pool of worker threads woken and waited for with
 * semaphores, the keyboard polled, DRAWS textured quads each with a transform, a texture and a viewport of its own, and a present that
 * does not wait for the display. After WARM frames the program times FRAMES frames and writes "frames microseconds" to C:\game_load9.txt;
 * a failure writes "FAIL step hresult" there and exits with 1. */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>

#define WIDE 1280
#define HIGH 720
#define WARM 60
#define FRAMES 600
#define DRAWS 400
#define TEXTURES 8
#define WORKERS 6
#define COLUMNS 20
#define FORMAT (D3DFVF_XYZ | D3DFVF_TEX1)

struct vertex { float x, y, z, u, v; };

static HANDLE start_work, work_done;
static volatile LONG checksum;

static void write_text(const char *text)
{
	DWORD count;
	HANDLE file = CreateFileW(L"C:\\game_load9.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, text, (DWORD)lstrlenA(text), &count, NULL);
	CloseHandle(file);
}

static void check(const char *step, HRESULT result)
{
	char text[96];
	if (SUCCEEDED(result))
		return;
	wsprintfA(text, "FAIL %s %08lx", step, (unsigned long)result);
	write_text(text);
	ExitProcess(1);
}

static DWORD WINAPI worker(void *parameter)
{
	unsigned seed = (unsigned)(ULONG_PTR)parameter;
	for (;;) {
		WaitForSingleObject(start_work, INFINITE);
		for (int round = 0; round < 2000; ++round)
			seed = seed * 1103515245u + 12345u;
		InterlockedAdd(&checksum, (LONG)(seed >> 16));
		ReleaseSemaphore(work_done, 1, NULL);
	}
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

/* Textures of 64 by 64 texels, each a checkerboard of its own colour. */
static void make_textures(IDirect3DDevice9 *device, IDirect3DTexture9 **textures)
{
	for (unsigned index = 0; index < TEXTURES; ++index) {
		D3DLOCKED_RECT locked;
		check("texture", IDirect3DDevice9_CreateTexture(device, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &textures[index], NULL));
		check("lock texture", IDirect3DTexture9_LockRect(textures[index], 0, &locked, NULL, 0));
		for (unsigned row = 0; row < 64; ++row) {
			DWORD *texels = (DWORD *)((BYTE *)locked.pBits + row * (unsigned)locked.Pitch);
			for (unsigned column = 0; column < 64; ++column)
				texels[column] = (row / 8 + column / 8) & 1 ? D3DCOLOR_XRGB(40 * index / 2, 64, 255 - 30 * index) : D3DCOLOR_XRGB(255, 32 * index, 128);
		}
		check("unlock texture", IDirect3DTexture9_UnlockRect(textures[index], 0));
	}
}

static void draw_frame(IDirect3DDevice9 *device, IDirect3DTexture9 **textures, int number)
{
	static int keys;
	D3DMATRIX world = {0};
	world._11 = world._22 = 0.9f;
	world._33 = world._44 = 1;
	ReleaseSemaphore(start_work, WORKERS, NULL);
	for (int key = 0; key < 8; ++key)
		keys += (GetAsyncKeyState(VK_LEFT + key % 4) & 0x8000) != 0;
	const D3DVIEWPORT9 whole = {0, 0, WIDE, HIGH, 0, 1};
	check("viewport", IDirect3DDevice9_SetViewport(device, &whole));
	check("clear", IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(25, 25, 50 + number % 32), 1, 0));
	check("begin", IDirect3DDevice9_BeginScene(device));
	for (unsigned index = 0; index < DRAWS; ++index) {
		const D3DVIEWPORT9 tile = {index % COLUMNS * (WIDE / COLUMNS), index / COLUMNS * (HIGH / (DRAWS / COLUMNS)), WIDE / COLUMNS,
			HIGH / (DRAWS / COLUMNS), 0, 1};
		world._41 = 0.1f * (float)((number + (int)index) % 16) / 16;
		check("tile", IDirect3DDevice9_SetViewport(device, &tile));
		check("transform", IDirect3DDevice9_SetTransform(device, D3DTS_WORLD, &world));
		check("set texture", IDirect3DDevice9_SetTexture(device, 0, (IDirect3DBaseTexture9 *)textures[index % TEXTURES]));
		check("draw", IDirect3DDevice9_DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2));
	}
	check("end", IDirect3DDevice9_EndScene(device));
	for (int index = 0; index < WORKERS; ++index)
		WaitForSingleObject(work_done, INFINITE);
	check("present", IDirect3DDevice9_Present(device, NULL, NULL, NULL, NULL));
	pump();
}

void __stdcall entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	const WNDCLASSW class_info = {0, DefWindowProcW, 0, 0, instance, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), NULL, NULL, L"RavenGameLoad9"};
	RegisterClassW(&class_info);
	RECT frame = {0, 0, WIDE, HIGH};
	const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
	AdjustWindowRect(&frame, style, FALSE);
	HWND window = CreateWindowExW(0, L"RavenGameLoad9", L"Direct3D 9 game load", style, 0, 0, frame.right - frame.left, frame.bottom - frame.top,
		NULL, NULL, instance, NULL);
	check("window", window ? S_OK : E_FAIL);
	ShowWindow(window, SW_SHOW);
	pump();

	IDirect3D9 *direct3d = Direct3DCreate9(D3D_SDK_VERSION);
	check("Direct3D 9", direct3d ? S_OK : E_FAIL);
	D3DPRESENT_PARAMETERS parameters = {0};
	parameters.BackBufferWidth = WIDE;
	parameters.BackBufferHeight = HIGH;
	parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
	parameters.BackBufferCount = 1;
	parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
	parameters.hDeviceWindow = window;
	parameters.Windowed = TRUE;
	parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
	IDirect3DDevice9 *device = NULL;
	check("device", IDirect3D9_CreateDevice(direct3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, 
		D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device));
	IDirect3DTexture9 *textures[TEXTURES];
	make_textures(device, textures);

	const struct vertex vertices[4] = {{-1, -1, 0.5f, 0, 1}, {-1, 1, 0.5f, 0, 0}, {1, -1, 0.5f, 1, 1}, {1, 1, 0.5f, 1, 0}};
	IDirect3DVertexBuffer9 *quad = NULL;
	struct vertex *target;
	check("vertex buffer", IDirect3DDevice9_CreateVertexBuffer(device, sizeof(vertices), D3DUSAGE_WRITEONLY, FORMAT, D3DPOOL_MANAGED, &quad, NULL));
	check("lock vertices", IDirect3DVertexBuffer9_Lock(quad, 0, 0, (void **)&target, 0));
	for (int index = 0; index < 4; ++index)
		target[index] = vertices[index];
	check("unlock vertices", IDirect3DVertexBuffer9_Unlock(quad));
	check("vertex source", IDirect3DDevice9_SetStreamSource(device, 0, quad, 0, sizeof(struct vertex)));
	check("vertex format", IDirect3DDevice9_SetFVF(device, FORMAT));
	check("lighting", IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE));
	check("culling", IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE));
	check("filter", IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR));

	start_work = CreateSemaphoreW(NULL, 0, WORKERS, NULL);
	work_done = CreateSemaphoreW(NULL, 0, WORKERS, NULL);
	for (int index = 0; index < WORKERS; ++index)
		check("worker", CreateThread(NULL, 0, worker, (void *)(ULONG_PTR)(index + 1), 0, NULL) ? S_OK : E_FAIL);
	LARGE_INTEGER frequency, start, end;
	QueryPerformanceFrequency(&frequency);
	for (int number = 0; number < WARM + FRAMES; ++number) {
		if (number == WARM)
			QueryPerformanceCounter(&start);
		draw_frame(device, textures, number);
	}
	QueryPerformanceCounter(&end);
	char text[64];
	wsprintfA(text, "%d %lu", FRAMES, (unsigned long)((end.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart));
	write_text(text);
	ExitProcess(0);
}
