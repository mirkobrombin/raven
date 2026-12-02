/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The partner of a Direct3D 11 device, the object DirectComposition, as WinUI ships it, asks the device for by a private interface. */
#pragma once

#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>

/* Whether an interface is the partner's, 26c5dc23-e49c-4b0a-8f79-e7b1ac804d32. */
BOOL is_partner(REFIID iid);
/* A new partner of the device, which takes over the reference to it the caller holds. */
HRESULT make_partner(ID3D11Device *device, void **object);
