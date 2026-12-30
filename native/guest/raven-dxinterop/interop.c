/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* WGL_NV_DX_interop and WGL_NV_DX_interop2: textures, surfaces and buffers of Direct3D that OpenGL reads and draws to. A program locks an
 * object before OpenGL touches it and unlocks it before Direct3D does, and these are the moments its pixels pass from one to the other:
 * OpenGL works on a texture, renderbuffer or buffer of its own with the same size and format. The host's wglGetProcAddress hands out these
 * functions. */
#define INITGUID
#include "interop.h"

enum { READ_ONLY = 0, READ_WRITE = 1, WRITE_DISCARD = 2 };

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

BOOL WINAPI wglDXSetResourceShareHandleNV(void *resource, HANDLE handle)
{
	(void)resource;
	return handle ? TRUE : refuse(ERROR_INVALID_HANDLE);
}

HANDLE WINAPI wglDXOpenDeviceNV(void *given)
{
	IUnknown *const unknown = given;
	device *self;
	if (!given || !(self = ALLOC(sizeof *self))) {
		SetLastError(given ? ERROR_OUTOFMEMORY : ERROR_OPEN_FAILED);
		return NULL;
	}
	/* A device of Direct3D 10 is one of 11 as well. */
	if (SUCCEEDED(IUnknown_QueryInterface(unknown, &IID_ID3D11Device, (void **)&self->eleven))) {
		ID3D11Device_GetImmediateContext(self->eleven, &self->context);
		self->calls = &direct_eleven;
	} else if (SUCCEEDED(IUnknown_QueryInterface(unknown, &IID_IDirect3DDevice9, (void **)&self->nine)))
		self->calls = &direct_nine;
	else {
		FREE(self);
		SetLastError(ERROR_NOT_SUPPORTED);
		return NULL;
	}
	return self;
}

BOOL WINAPI wglDXCloseDeviceNV(HANDLE handle)
{
	device *const self = handle;
	if (!self)
		return refuse(ERROR_INVALID_HANDLE);
	if (self->objects)
		return refuse(ERROR_BUSY);
	if (self->context)
		ID3D11DeviceContext_Release(self->context);
	if (self->eleven)
		ID3D11Device_Release(self->eleven);
	if (self->nine)
		IDirect3DDevice9_Release(self->nine);
	FREE(self);
	return TRUE;
}

HANDLE WINAPI wglDXRegisterObjectNV(HANDLE handle, void *resource, GLuint name, GLenum type, GLenum access)
{
	device *const self = handle;
	object *made;
	DWORD error = 0;
	if (!self || !wglGetCurrentContext())
		error = ERROR_INVALID_HANDLE;
	else if (!name || access > WRITE_DISCARD)
		error = ERROR_INVALID_DATA;
	else if (!resource || !gl_ready())
		error = ERROR_OPEN_FAILED;
	if (error || !(made = ALLOC(sizeof *made))) {
		SetLastError(error ? error : ERROR_OUTOFMEMORY);
		return NULL;
	}
	made->owner = self;
	made->resource = resource;
	made->name = name;
	made->type = type;
	made->access = access;
	IUnknown_AddRef(made->resource);
	if (!self->calls->open(self, made) || !gl_make(made)) {
		self->calls->close(made);
		IUnknown_Release(made->resource);
		FREE(made);
		SetLastError(ERROR_OPEN_FAILED);
		return NULL;
	}
	InterlockedIncrement(&self->objects);
	return made;
}

BOOL WINAPI wglDXUnregisterObjectNV(HANDLE handle, HANDLE which)
{
	device *const self = handle;
	object *const gone = which;
	if (!self || !gone || gone->owner != self)
		return refuse(ERROR_INVALID_HANDLE);
	if (gone->locked)
		return refuse(ERROR_BUSY);
	self->calls->close(gone);
	IUnknown_Release(gone->resource);
	FREE(gone);
	InterlockedDecrement(&self->objects);
	return TRUE;
}

BOOL WINAPI wglDXObjectAccessNV(HANDLE which, GLenum access)
{
	object *const of = which;
	if (!of || access > WRITE_DISCARD)
		return refuse(ERROR_INVALID_DATA);
	if (of->locked)
		return refuse(ERROR_BUSY);
	of->access = access;
	return TRUE;
}

/* Whether all are objects of the device, each named once, and in the state they must be in. */
static BOOL agree(const device *self, GLint count, HANDLE *objects, BOOL locked)
{
	GLint index, before;
	if (!self || count < 0 || (count && !objects))
		return refuse(ERROR_INVALID_DATA);
	for (index = 0; index < count; ++index) {
		const object *const of = objects[index];
		if (!of || of->owner != self)
			return refuse(ERROR_INVALID_DATA);
		if (of->locked != locked)
			return refuse(locked ? ERROR_NOT_LOCKED : ERROR_BUSY);
		for (before = 0; before < index; ++before)
			if (objects[before] == of)
				return refuse(locked ? ERROR_NOT_LOCKED : ERROR_BUSY);
	}
	return TRUE;
}

BOOL WINAPI wglDXLockObjectsNV(HANDLE handle, GLint count, HANDLE *objects)
{
	device *const self = handle;
	GLint index;
	if (!agree(self, count, objects, FALSE))
		return FALSE;
	for (index = 0; index < count; ++index) {
		object *const of = objects[index];
		if (of->access != WRITE_DISCARD && !(self->calls->fetch(of) && gl_take(of)))
			return refuse(ERROR_LOCK_FAILED);
	}
	for (index = 0; index < count; ++index)
		((object *)objects[index])->locked = TRUE;
	return TRUE;
}

BOOL WINAPI wglDXUnlockObjectsNV(HANDLE handle, GLint count, HANDLE *objects)
{
	device *const self = handle;
	GLint index;
	if (!agree(self, count, objects, TRUE))
		return FALSE;
	for (index = 0; index < count; ++index) {
		object *const of = objects[index];
		if (of->access != READ_ONLY && !(gl_give(of) && self->calls->store(of)))
			return refuse(ERROR_LOCK_FAILED);
	}
	for (index = 0; index < count; ++index)
		((object *)objects[index])->locked = FALSE;
	return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
