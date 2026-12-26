/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the library does not do. Tools that prepare a program's data call most of these, and hardly a program that runs does. */
#include <windows.h>

/* The words a function takes are those a 32-bit caller expects it to clear. */
#define ONE const void *
#define TWO ONE, ONE
#define FOUR TWO, TWO
#define FIVE FOUR, ONE
#define SIX FOUR, TWO
#define SEVEN SIX, ONE
#define EIGHT FOUR, FOUR
#define TEN EIGHT, TWO
#define ELEVEN TEN, ONE
#define SIXTEEN EIGHT, EIGHT
#define SEVENTEEN SIXTEEN, ONE
#define NINETEEN SEVENTEEN, TWO
#define REFUSED(name, words) HRESULT WINAPI name(words) { return E_NOTIMPL; }

/* Shapes that are simplified by degrees: the outcome would be another shape than the one asked for. */
REFUSED(D3DXCreatePMeshFromStream, SEVEN)
REFUSED(D3DXCreateSPMesh, FIVE)
REFUSED(D3DXGeneratePMesh, SEVEN)
REFUSED(D3DXSimplifyMesh, SEVEN)

/* Meshes of patches, which the hardware had to know. */
REFUSED(D3DXCreateNPatchMesh, TWO)
REFUSED(D3DXCreatePatchMesh, SEVEN)
REFUSED(D3DXLoadPatchMeshFromXof, SEVEN)
REFUSED(D3DXValidPatchMesh, FOUR)

/* Light that is worked out ahead of time. */
REFUSED(D3DXCreatePRTBuffer, FOUR)
REFUSED(D3DXCreatePRTBufferTex, FIVE)
REFUSED(D3DXCreatePRTCompBuffer, SEVEN)
REFUSED(D3DXCreatePRTEngine, FIVE)
REFUSED(D3DXLoadPRTBufferFromFileA, TWO)
REFUSED(D3DXLoadPRTBufferFromFileW, TWO)
REFUSED(D3DXLoadPRTCompBufferFromFileA, TWO)
REFUSED(D3DXLoadPRTCompBufferFromFileW, TWO)
REFUSED(D3DXSHPRTCompSplitMeshSC, SIXTEEN)
REFUSED(D3DXSHPRTCompSuperCluster, SIX)
REFUSED(D3DXSavePRTBufferToFileA, TWO)
REFUSED(D3DXSavePRTBufferToFileW, TWO)
REFUSED(D3DXSavePRTCompBufferToFileA, TWO)
REFUSED(D3DXSavePRTCompBufferToFileW, TWO)

/* Texture atlases and what is measured for them. */
REFUSED(D3DXComputeIMTFromPerTexelSignal, ELEVEN)
REFUSED(D3DXComputeIMTFromPerVertexSignal, EIGHT)
REFUSED(D3DXComputeIMTFromSignal, TEN)
REFUSED(D3DXComputeIMTFromTexture, SEVEN)
REFUSED(D3DXCreateTextureGutterHelper, FIVE)
REFUSED(D3DXUVAtlasCreate, NINETEEN)
REFUSED(D3DXUVAtlasPack, ELEVEN)
REFUSED(D3DXUVAtlasPartition, SEVENTEEN)

/* Fragments of shaders, which the library gave up after version 36. */
REFUSED(D3DXGatherFragments, SEVEN)
REFUSED(D3DXGatherFragmentsFromFileA, SIX)
REFUSED(D3DXGatherFragmentsFromFileW, SIX)
REFUSED(D3DXGatherFragmentsFromResourceA, SEVEN)
REFUSED(D3DXGatherFragmentsFromResourceW, SEVEN)
