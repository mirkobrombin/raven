/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Vertex declarations and the older codes for them, and the values a declaration describes. */
#include "mesh.h"

static const BYTE sizes[] = {4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8};

UINT element_size(BYTE type)
{
	return type < COUNT(sizes) ? sizes[type] : 0;
}

void read_element(const void *from, BYTE type, D3DXVECTOR4 *out)
{
	const float *const numbers = from;
	const BYTE *const bytes = from;
	const SHORT *const shorts = from;
	const WORD *const words = from;
	const DWORD bits = *(const DWORD *)from;
	*out = (D3DXVECTOR4){0, 0, 0, 1};
	switch (type) {
	case D3DDECLTYPE_FLOAT4: out->w = numbers[3]; /* fall through */
	case D3DDECLTYPE_FLOAT3: out->z = numbers[2]; /* fall through */
	case D3DDECLTYPE_FLOAT2: out->y = numbers[1]; /* fall through */
	case D3DDECLTYPE_FLOAT1: out->x = numbers[0]; break;
	case D3DDECLTYPE_D3DCOLOR: *out = (D3DXVECTOR4){bytes[2] / 255.0f, bytes[1] / 255.0f, bytes[0] / 255.0f, bytes[3] / 255.0f}; break;
	case D3DDECLTYPE_UBYTE4: *out = (D3DXVECTOR4){bytes[0], bytes[1], bytes[2], bytes[3]}; break;
	case D3DDECLTYPE_UBYTE4N: *out = (D3DXVECTOR4){bytes[0] / 255.0f, bytes[1] / 255.0f, bytes[2] / 255.0f, bytes[3] / 255.0f}; break;
	case D3DDECLTYPE_SHORT4: out->z = shorts[2]; out->w = shorts[3]; /* fall through */
	case D3DDECLTYPE_SHORT2: out->x = shorts[0]; out->y = shorts[1]; break;
	case D3DDECLTYPE_SHORT4N: out->z = shorts[2] / 32767.0f; out->w = shorts[3] / 32767.0f; /* fall through */
	case D3DDECLTYPE_SHORT2N: out->x = shorts[0] / 32767.0f; out->y = shorts[1] / 32767.0f; break;
	case D3DDECLTYPE_USHORT4N: out->z = words[2] / 65535.0f; out->w = words[3] / 65535.0f; /* fall through */
	case D3DDECLTYPE_USHORT2N: out->x = words[0] / 65535.0f; out->y = words[1] / 65535.0f; break;
	case D3DDECLTYPE_UDEC3: out->x = (float)(bits & 1023); out->y = (float)(bits >> 10 & 1023); out->z = (float)(bits >> 20 & 1023); break;
	case D3DDECLTYPE_DEC3N:
		out->x = (float)((INT)(bits << 22) >> 22) / 511.0f;
		out->y = (float)((INT)(bits << 12) >> 22) / 511.0f;
		out->z = (float)((INT)(bits << 2) >> 22) / 511.0f;
		break;
	case D3DDECLTYPE_FLOAT16_4: D3DXFloat16To32Array(&out->x, from, 4); break;
	case D3DDECLTYPE_FLOAT16_2: D3DXFloat16To32Array(&out->x, from, 2); break;
	}
}

static INT scaled(float value, float lowest, float scale)
{
	const float held = MIN(MAX(value, lowest), 1.0f) * scale;
	return (INT)(held < 0 ? held - 0.5f : held + 0.5f);
}
