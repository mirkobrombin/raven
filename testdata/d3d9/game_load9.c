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

