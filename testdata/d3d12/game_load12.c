/* Direct3D 12 workload shaped like a game's frame, for measuring the frame rate in seconds instead of starting a real game. Each frame
 * the render thread wakes WORKERS threads with a semaphore; each records its share of DRAWS textured quads into a command list of its own,
 * writing a shader resource view into the shader-visible heap for every draw, as an engine refreshes its descriptor tables, and reports
 * back with another semaphore. Meanwhile the render thread polls the keyboard with GetAsyncKeyState; it then executes the lists, presents
 * without waiting for the display and waits for the frame's fence with an event. After WARM frames the program times FRAMES frames with
 * the performance counter and writes "frames microseconds draws workers" to C:\game_load12.txt; a failure writes "FAIL step hresult"
 * there and exits with 1. */
#define COBJMACROS
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "tex5_shaders.h"

#define WIDE 1280
#define HIGH 720
#define WARM 60
#define FRAMES 600
#define DRAWS 480
#define TEXTURES 8
#define TEXELS 64
#define WORKERS 6
#define COLUMNS 24
#define BUFFERS 2

struct vertex { float x, y, z; float u, v; };

struct frame_state {
	ID3D12Device *device;
	ID3D12RootSignature *root;
	ID3D12PipelineState *state;
	ID3D12DescriptorHeap *heaps[2];
	D3D12_CPU_DESCRIPTOR_HANDLE target;
	D3D12_CPU_DESCRIPTOR_HANDLE views;
	D3D12_GPU_DESCRIPTOR_HANDLE views_gpu;
	D3D12_GPU_DESCRIPTOR_HANDLE sampler_gpu;
	UINT view_step;
	D3D12_VERTEX_BUFFER_VIEW quad;
	ID3D12Resource *textures[TEXTURES];
	int frame_number;
};

struct worker_state {
	int index;
	ID3D12CommandAllocator *allocator;
	ID3D12GraphicsCommandList *list;
};

static struct frame_state shared;
static struct worker_state workers[WORKERS];
static HANDLE start_work, work_done;
static volatile LONG stopping, failed;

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
	write_text(L"C:\\game_load12.txt", text);
	ExitProcess(1);
}

#define CHECK(step, call) do { HRESULT checked = (call); if (FAILED(checked)) fail(step, checked); } while (0)

static void barrier(ID3D12GraphicsCommandList *list, ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
	D3D12_RESOURCE_BARRIER item = {D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, D3D12_RESOURCE_BARRIER_FLAG_NONE};
	item.Transition.pResource = resource;
	item.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	item.Transition.StateBefore = before;
	item.Transition.StateAfter = after;
	ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &item);
}

