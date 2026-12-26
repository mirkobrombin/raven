/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions of d3d10.dll that make devices and compile shaders and effects. */
#include "device.h"
#include <d3d10effect.h>
#include <d3d10shader.h>
#include <d3dcompiler.h>

/* The toolchain has the function in its import library alone. */
HRESULT WINAPI D3DDisassemble10Effect(ID3D10Effect *effect, UINT flags, ID3DBlob **out);

HRESULT WINAPI D3D10CreateDevice(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, UINT version, ID3D10Device **out)
{
	(void)version;
	return device_create(adapter, type, software, flags, D3D10_FEATURE_LEVEL_10_0, &IID_ID3D10Device, (void **)out);
}

HRESULT WINAPI D3D10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, UINT version, DXGI_SWAP_CHAIN_DESC *desc,
	IDXGISwapChain **chain, ID3D10Device **out)
{
	ID3D10Device *device = NULL;
	if (chain)
		*chain = NULL;
	if (out)
		*out = NULL;
	HRESULT result = D3D10CreateDevice(adapter, type, software, flags, version, &device);
	if (SUCCEEDED(result) && chain && desc)
		result = device_swap_chain(device, desc, chain);
	if (SUCCEEDED(result) && out)
		*out = device;
	else if (device)
		ID3D10Device_Release(device);
	return result;
}

HRESULT WINAPI D3D10CreateBlob(SIZE_T size, ID3D10Blob **out)
{
	return D3DCreateBlob(size, out);
}

/* ---- compiling ---- */

HRESULT WINAPI D3D10CompileShader(const char *text, SIZE_T size, const char *name, const D3D10_SHADER_MACRO *defines, ID3D10Include *include, const char *entry,
	const char *profile, UINT flags, ID3D10Blob **code, ID3D10Blob **errors)
{
	return D3DCompile(text, size, name, defines, include, entry, profile, flags, 0, code, errors);
}

HRESULT WINAPI D3D10CompileEffectFromMemory(void *text, SIZE_T size, const char *name, const D3D10_SHADER_MACRO *defines, ID3D10Include *include, UINT shader_flags,
	UINT effect_flags, ID3D10Blob **code, ID3D10Blob **errors)
{
	return D3DCompile(text, size, name, defines, include, NULL, "fx_4_0", shader_flags, effect_flags, code, errors);
}

HRESULT WINAPI D3D10PreprocessShader(const char *text, SIZE_T size, const char *name, const D3D10_SHADER_MACRO *defines, ID3D10Include *include, ID3D10Blob **out,
	ID3D10Blob **errors)
{
	return D3DPreprocess(text, size, name, defines, include, out, errors);
}

HRESULT WINAPI D3D10DisassembleShader(const void *code, SIZE_T size, BOOL color, const char *comments, ID3D10Blob **out)
{
	return D3DDisassemble(code, size, color ? D3D_DISASM_ENABLE_COLOR_CODE : 0, comments, out);
}

HRESULT WINAPI D3D10DisassembleEffect(ID3D10Effect *effect, BOOL color, ID3D10Blob **out)
{
	return D3DDisassemble10Effect(effect, color ? D3D_DISASM_ENABLE_COLOR_CODE : 0, out);
}

HRESULT WINAPI D3D10ReflectShader(const void *code, SIZE_T size, ID3D10ShaderReflection **out)
{
	/* The compiler library answers no caller by this interface, so it has a name of its own for it. */
	HRESULT (WINAPI *const reflect)(const void *, SIZE_T, void **) = (void *)GetProcAddress(GetModuleHandleW(L"d3dcompiler_47.dll"), "raven_reflect_10");
	return reflect ? reflect(code, size, (void **)out) : E_FAIL;
}

HRESULT WINAPI D3D10GetInputSignatureBlob(const void *code, SIZE_T size, ID3D10Blob **out)
{
	return D3DGetInputSignatureBlob(code, size, out);
}

HRESULT WINAPI D3D10GetOutputSignatureBlob(const void *code, SIZE_T size, ID3D10Blob **out)
{
	return D3DGetOutputSignatureBlob(code, size, out);
}

HRESULT WINAPI D3D10GetInputAndOutputSignatureBlob(const void *code, SIZE_T size, ID3D10Blob **out)
{
	return D3DGetInputAndOutputSignatureBlob(code, size, out);
}

HRESULT WINAPI D3D10GetShaderDebugInfo(const void *code, SIZE_T size, ID3D10Blob **out)
{
	return D3DGetDebugInfo(code, size, out);
}

/* ---- profiles ---- */

/* The best profile for a device: only one made as a device of 10.1 has another level than 10.0. */
static D3D10_FEATURE_LEVEL1 level_of(ID3D10Device *device)
{
	ID3D10Device1 *newer = NULL;
	D3D10_FEATURE_LEVEL1 level = D3D10_FEATURE_LEVEL_10_0;
	if (device && SUCCEEDED(ID3D10Device_QueryInterface(device, &IID_ID3D10Device1, (void **)&newer))) {
		level = ID3D10Device1_GetFeatureLevel(newer);
		ID3D10Device1_Release(newer);
	}
	return level;
}

const char *WINAPI D3D10GetVertexShaderProfile(ID3D10Device *device)
{
	const D3D10_FEATURE_LEVEL1 level = level_of(device);
	return level == D3D10_FEATURE_LEVEL_10_1 ? "vs_4_1" : level == D3D10_FEATURE_LEVEL_10_0 ? "vs_4_0" : level == D3D10_FEATURE_LEVEL_9_3 ? "vs_4_0_level_9_3" :
		"vs_4_0_level_9_1";
}

const char *WINAPI D3D10GetGeometryShaderProfile(ID3D10Device *device)
{
	const D3D10_FEATURE_LEVEL1 level = level_of(device);
	return level == D3D10_FEATURE_LEVEL_10_1 ? "gs_4_1" : level == D3D10_FEATURE_LEVEL_10_0 ? "gs_4_0" : NULL;
}

const char *WINAPI D3D10GetPixelShaderProfile(ID3D10Device *device)
{
	const D3D10_FEATURE_LEVEL1 level = level_of(device);
	return level == D3D10_FEATURE_LEVEL_10_1 ? "ps_4_1" : level == D3D10_FEATURE_LEVEL_10_0 ? "ps_4_0" : level == D3D10_FEATURE_LEVEL_9_3 ? "ps_4_0_level_9_3" :
		"ps_4_0_level_9_1";
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
