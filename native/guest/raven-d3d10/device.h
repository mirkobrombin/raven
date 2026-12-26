/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What d3d10.dll and d3d10_1.dll make devices with. */
#pragma once

#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d10_1.h>

/* A device as the interface asked for. With no place for it the call only says whether one can be made, with S_FALSE. */
HRESULT device_create(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, D3D10_FEATURE_LEVEL1 level, REFIID iid, void **result);
HRESULT device_swap_chain(ID3D10Device *device, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **out);
