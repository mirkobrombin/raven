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

	ID3D12Device *device = NULL;
	CHECK("device", D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device));
	shared.device = device;
	D3D12_COMMAND_QUEUE_DESC queue_desc = {D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
	ID3D12CommandQueue *queue = NULL;
	CHECK("queue", ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
	IDXGIFactory4 *factory = NULL;
	CHECK("factory", CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory));
	DXGI_SWAP_CHAIN_DESC1 swap_desc = {WIDE, HIGH, DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, BUFFERS,
		DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_UNSPECIFIED, 0};
	IDXGISwapChain1 *swap1 = NULL;
	CHECK("swap chain", IDXGIFactory4_CreateSwapChainForHwnd(factory, (IUnknown *)queue, window, &swap_desc, NULL, NULL, &swap1));
	IDXGISwapChain3 *swap = NULL;
	CHECK("swap chain 3", IDXGISwapChain1_QueryInterface(swap1, &IID_IDXGISwapChain3, (void **)&swap));

	ID3D12DescriptorHeap *rtv_heap = heap_of(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, BUFFERS, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, "rtv heap");
	D3D12_CPU_DESCRIPTOR_HANDLE rtv[BUFFERS];
	rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtv_heap, &rtv[0]);
	rtv[1].ptr = rtv[0].ptr + ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	ID3D12Resource *back[BUFFERS];
	for (UINT index = 0; index < BUFFERS; ++index) {
		CHECK("back buffer", IDXGISwapChain3_GetBuffer(swap, index, &IID_ID3D12Resource, (void **)&back[index]));
		ID3D12Device_CreateRenderTargetView(device, back[index], NULL, rtv[index]);
	}

	/* Root signature: a table with the texture, a table with the sampler and four root constants for the tint, as tex.hlsl reads them. */
	D3D12_DESCRIPTOR_RANGE view_range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
	D3D12_DESCRIPTOR_RANGE sampler_range = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
	D3D12_ROOT_PARAMETER parameters[3] = {0};
	parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	parameters[0].DescriptorTable.NumDescriptorRanges = 1;
	parameters[0].DescriptorTable.pDescriptorRanges = &view_range;
	parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
	parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	parameters[1].DescriptorTable.NumDescriptorRanges = 1;
	parameters[1].DescriptorTable.pDescriptorRanges = &sampler_range;
	parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
	parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
	parameters[2].Constants.Num32BitValues = 4;
	parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
	D3D12_ROOT_SIGNATURE_DESC root_desc = {3, parameters, 0, NULL, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
	ID3DBlob *serialized = NULL, *errors = NULL;
	CHECK("serialize root signature", D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
	CHECK("root signature", ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(serialized), ID3D10Blob_GetBufferSize(serialized),
		&IID_ID3D12RootSignature, (void **)&shared.root));
	D3D12_INPUT_ELEMENT_DESC elements[] = {
		{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		{"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
	};
	D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {0};
	pipeline.pRootSignature = shared.root;
	pipeline.VS.pShaderBytecode = tex5_vs;
	pipeline.VS.BytecodeLength = sizeof(tex5_vs);
	pipeline.PS.pShaderBytecode = tex5_ps;
	pipeline.PS.BytecodeLength = sizeof(tex5_ps);
	pipeline.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	pipeline.SampleMask = 0xffffffffu;
	pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	pipeline.RasterizerState.DepthClipEnable = TRUE;
	pipeline.InputLayout.pInputElementDescs = elements;
	pipeline.InputLayout.NumElements = 2;
	pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pipeline.NumRenderTargets = 1;
	pipeline.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
	pipeline.SampleDesc.Count = 1;
	CHECK("pipeline", ID3D12Device_CreateGraphicsPipelineState(device, &pipeline, &IID_ID3D12PipelineState, (void **)&shared.state));

	/* The quad and the texels of every texture go through one upload buffer: the quad first, then each texture's rows 256 bytes apart. */
	D3D12_HEAP_PROPERTIES default_heap = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
	D3D12_HEAP_PROPERTIES upload_heap = {D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
	const UINT64 texture_bytes = 256 * TEXELS, texels_start = 512;
	D3D12_RESOURCE_DESC upload_desc = {D3D12_RESOURCE_DIMENSION_BUFFER, 0, texels_start + texture_bytes * TEXTURES, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0},
		D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
	ID3D12Resource *upload = NULL;
	CHECK("upload buffer", ID3D12Device_CreateCommittedResource(device, &upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc, D3D12_RESOURCE_STATE_GENERIC_READ,
		NULL, &IID_ID3D12Resource, (void **)&upload));
	BYTE *mapped = NULL;
	CHECK("map upload", ID3D12Resource_Map(upload, 0, NULL, (void **)&mapped));
	const struct vertex vertices[6] = {{-1, -1, 0.5f, 0, 1}, {-1, 1, 0.5f, 0, 0}, {1, 1, 0.5f, 1, 0}, {-1, -1, 0.5f, 0, 1}, {1, 1, 0.5f, 1, 0},
		{1, -1, 0.5f, 1, 1}};
	for (unsigned index = 0; index < sizeof vertices; ++index)
		mapped[index] = ((const BYTE *)vertices)[index];
	for (int texture = 0; texture < TEXTURES; ++texture)
		for (int row = 0; row < TEXELS; ++row)
			for (int column = 0; column < TEXELS; ++column) {
				BYTE *texel = mapped + texels_start + texture_bytes * texture + row * 256 + column * 4;
				const int light = ((row / 8 + column / 8) & 1) == 0;
				texel[0] = (BYTE)(light ? 255 : 40 * texture);
				texel[1] = (BYTE)(light ? 32 * texture : 64);
				texel[2] = (BYTE)(light ? 128 : 255 - 30 * texture);
				texel[3] = 255;
			}
	ID3D12Resource_Unmap(upload, 0, NULL);
	shared.quad.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(upload);
	shared.quad.SizeInBytes = sizeof vertices;
	shared.quad.StrideInBytes = sizeof(struct vertex);

	ID3D12CommandAllocator *allocator = NULL;
	CHECK("allocator", ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator));
	ID3D12GraphicsCommandList *begin = NULL, *end_list = NULL;
	CHECK("begin list", ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&begin));
	D3D12_RESOURCE_DESC texture_desc = {D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, TEXELS, TEXELS, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
		D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_NONE};
	for (int texture = 0; texture < TEXTURES; ++texture) {
		CHECK("texture", ID3D12Device_CreateCommittedResource(device, &default_heap, D3D12_HEAP_FLAG_NONE, &texture_desc, D3D12_RESOURCE_STATE_COPY_DEST,
			NULL, &IID_ID3D12Resource, (void **)&shared.textures[texture]));
		D3D12_TEXTURE_COPY_LOCATION destination = {shared.textures[texture], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
		D3D12_TEXTURE_COPY_LOCATION source = {upload, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
		source.PlacedFootprint.Offset = texels_start + texture_bytes * texture;
		source.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		source.PlacedFootprint.Footprint.Width = TEXELS;
		source.PlacedFootprint.Footprint.Height = TEXELS;
		source.PlacedFootprint.Footprint.Depth = 1;
		source.PlacedFootprint.Footprint.RowPitch = 256;
		ID3D12GraphicsCommandList_CopyTextureRegion(begin, &destination, 0, 0, 0, &source, NULL);
		barrier(begin, shared.textures[texture], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}
	CHECK("close upload", ID3D12GraphicsCommandList_Close(begin));
	ID3D12Fence *fence = NULL;
	CHECK("fence", ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
	HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	UINT64 fence_value = 1;
	ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList **)&begin);
	CHECK("signal upload", ID3D12CommandQueue_Signal(queue, fence, fence_value));
	CHECK("completion upload", ID3D12Fence_SetEventOnCompletion(fence, fence_value, event));
	if (WaitForSingleObject(event, 20000) != WAIT_OBJECT_0)
		fail("wait upload", 0);
	CHECK("end list", ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&end_list));
	CHECK("close end list", ID3D12GraphicsCommandList_Close(end_list));

	shared.heaps[0] = heap_of(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, DRAWS, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, "view heap");
	shared.heaps[1] = heap_of(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, "sampler heap");
	shared.heaps[0]->lpVtbl->GetCPUDescriptorHandleForHeapStart(shared.heaps[0], &shared.views);
	shared.heaps[0]->lpVtbl->GetGPUDescriptorHandleForHeapStart(shared.heaps[0], &shared.views_gpu);
	shared.view_step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	D3D12_CPU_DESCRIPTOR_HANDLE sampler;
	shared.heaps[1]->lpVtbl->GetCPUDescriptorHandleForHeapStart(shared.heaps[1], &sampler);
	shared.heaps[1]->lpVtbl->GetGPUDescriptorHandleForHeapStart(shared.heaps[1], &shared.sampler_gpu);
	D3D12_SAMPLER_DESC sampler_desc = {D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_WRAP,
		D3D12_TEXTURE_ADDRESS_MODE_WRAP, 0, 1, D3D12_COMPARISON_FUNC_NEVER, {0, 0, 0, 0}, 0, D3D12_FLOAT32_MAX};
	ID3D12Device_CreateSampler(device, &sampler_desc, sampler);

	start_work = CreateSemaphoreW(NULL, 0, WORKERS, NULL);
	work_done = CreateSemaphoreW(NULL, 0, WORKERS, NULL);
	if (!start_work || !work_done)
		fail("semaphores", HRESULT_FROM_WIN32(GetLastError()));
	HANDLE threads[WORKERS];
	for (int index = 0; index < WORKERS; ++index) {
		workers[index].index = index;
		CHECK("worker allocator", ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
			(void **)&workers[index].allocator));
		CHECK("worker list", ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, workers[index].allocator, NULL,
			&IID_ID3D12GraphicsCommandList, (void **)&workers[index].list));
		CHECK("close worker list", ID3D12GraphicsCommandList_Close(workers[index].list));
		if (!(threads[index] = CreateThread(NULL, 0, worker_thread, &workers[index], 0, NULL)))
			fail("worker", HRESULT_FROM_WIN32(GetLastError()));
	}

	ID3D12CommandList *lists[WORKERS + 2];
	lists[0] = (ID3D12CommandList *)begin;
	for (int index = 0; index < WORKERS; ++index)
		lists[index + 1] = (ID3D12CommandList *)workers[index].list;
	lists[WORKERS + 1] = (ID3D12CommandList *)end_list;
	LARGE_INTEGER frequency, start, end;
	QueryPerformanceFrequency(&frequency);
	int keys = 0;
	for (int frame_number = 0; frame_number < WARM + FRAMES; ++frame_number) {
		if (frame_number == WARM)
			QueryPerformanceCounter(&start);
		const UINT index = IDXGISwapChain3_GetCurrentBackBufferIndex(swap);
		shared.target = rtv[index];
		shared.frame_number = frame_number;
		ReleaseSemaphore(start_work, WORKERS, NULL);
		for (int key = 0; key < 8; ++key)
			keys += (GetAsyncKeyState(VK_LEFT + key % 4) & 0x8000) != 0;
		CHECK("reset allocator", ID3D12CommandAllocator_Reset(allocator));
		CHECK("reset begin", ID3D12GraphicsCommandList_Reset(begin, allocator, NULL));
		barrier(begin, back[index], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
		const float clear[4] = {0.1f, 0.1f, 0.2f + 0.3f * (float)(frame_number % 32) / 31, 1.0f};
		ID3D12GraphicsCommandList_ClearRenderTargetView(begin, rtv[index], clear, 0, NULL);
		CHECK("close begin", ID3D12GraphicsCommandList_Close(begin));
		CHECK("reset end", ID3D12GraphicsCommandList_Reset(end_list, allocator, NULL));
		barrier(end_list, back[index], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
		CHECK("close end", ID3D12GraphicsCommandList_Close(end_list));
		for (int worker = 0; worker < WORKERS; ++worker)
			WaitForSingleObject(work_done, INFINITE);
		if (failed)
			fail("record", 0);
		ID3D12CommandQueue_ExecuteCommandLists(queue, WORKERS + 2, lists);
		CHECK("present", IDXGISwapChain3_Present(swap, 0, 0));
		++fence_value;
		CHECK("signal", ID3D12CommandQueue_Signal(queue, fence, fence_value));
		CHECK("completion", ID3D12Fence_SetEventOnCompletion(fence, fence_value, event));
		if (WaitForSingleObject(event, 20000) != WAIT_OBJECT_0)
			fail("wait", 0);
		pump();
	}
	QueryPerformanceCounter(&end);
	stopping = 1;
	ReleaseSemaphore(start_work, WORKERS, NULL);
	WaitForMultipleObjects(WORKERS, threads, TRUE, 5000);
	char text[96];
	wsprintfA(text, "%d %lu %d %d", FRAMES, (unsigned long)((end.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart), DRAWS, WORKERS);
	write_text(L"C:\\game_load12.txt", text);
	ExitProcess(keys < 0 ? 2 : 0);
}
