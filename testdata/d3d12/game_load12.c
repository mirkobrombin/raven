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

/* Records draws index, index + WORKERS, ... of the frame into the worker's list. */
static void record(struct worker_state *worker)
{
	const struct frame_state *frame = &shared;
	ID3D12GraphicsCommandList *list = worker->list;
	if (FAILED(ID3D12CommandAllocator_Reset(worker->allocator)) || FAILED(ID3D12GraphicsCommandList_Reset(list, worker->allocator, frame->state))) {
		InterlockedExchange(&failed, 1);
		return;
	}
	ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 2, (ID3D12DescriptorHeap **)frame->heaps);
	ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, frame->root);
	ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, 1, frame->sampler_gpu);
	ID3D12GraphicsCommandList_OMSetRenderTargets(list, 1, &frame->target, FALSE, NULL);
	ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ID3D12GraphicsCommandList_IASetVertexBuffers(list, 0, 1, &frame->quad);
	const float tile_wide = (float)WIDE / COLUMNS, tile_high = (float)HIGH / (DRAWS / COLUMNS);
	D3D12_SHADER_RESOURCE_VIEW_DESC view_desc = {DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2, 3)};
	view_desc.Texture2D.MipLevels = 1;
	for (int draw = worker->index; draw < DRAWS; draw += WORKERS) {
		D3D12_CPU_DESCRIPTOR_HANDLE view = {frame->views.ptr + (SIZE_T)draw * frame->view_step};
		ID3D12Device_CreateShaderResourceView(frame->device, frame->textures[(draw + frame->frame_number) % TEXTURES], &view_desc, view);
		D3D12_GPU_DESCRIPTOR_HANDLE view_gpu = {frame->views_gpu.ptr + (UINT64)draw * frame->view_step};
		ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, 0, view_gpu);
		const float tint[4] = {0.5f + 0.5f * (float)((draw + frame->frame_number) % 16) / 15, 0.5f + 0.5f * (float)(draw % 7) / 6, 1.0f, 1.0f};
		ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(list, 2, 4, tint, 0);
		D3D12_VIEWPORT viewport = {tile_wide * (float)(draw % COLUMNS), tile_high * (float)(draw / COLUMNS), tile_wide, tile_high, 0, 1};
		D3D12_RECT scissor = {(LONG)viewport.TopLeftX, (LONG)viewport.TopLeftY, (LONG)(viewport.TopLeftX + tile_wide), (LONG)(viewport.TopLeftY + tile_high)};
		ID3D12GraphicsCommandList_RSSetViewports(list, 1, &viewport);
		ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &scissor);
		ID3D12GraphicsCommandList_DrawInstanced(list, 6, 1, 0, 0);
	}
	if (FAILED(ID3D12GraphicsCommandList_Close(list)))
		InterlockedExchange(&failed, 1);
}

static DWORD WINAPI worker_thread(void *parameter)
{
	struct worker_state *worker = parameter;
	for (;;) {
		WaitForSingleObject(start_work, INFINITE);
		if (stopping)
			return 0;
		record(worker);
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

static ID3D12DescriptorHeap *heap_of(ID3D12Device *device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, D3D12_DESCRIPTOR_HEAP_FLAGS flags, const char *step)
{
	D3D12_DESCRIPTOR_HEAP_DESC desc = {type, count, flags, 0};
	ID3D12DescriptorHeap *heap = NULL;
	CHECK(step, ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap, (void **)&heap));
	return heap;
}

void __stdcall entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW class_info = {sizeof class_info, 0, procedure, 0, 0, instance, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, L"RavenGameLoad12", NULL};
	RegisterClassExW(&class_info);
	RECT frame_rect = {0, 0, WIDE, HIGH};
	AdjustWindowRect(&frame_rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
	HWND window = CreateWindowExW(0, L"RavenGameLoad12", L"Direct3D 12 game load", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
		frame_rect.right - frame_rect.left, frame_rect.bottom - frame_rect.top, NULL, NULL, instance, NULL);
	if (!window)
		fail("window", 0);
	ShowWindow(window, SW_SHOW);
	UpdateWindow(window);
	pump();

