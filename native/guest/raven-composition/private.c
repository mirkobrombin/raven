/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Three interfaces of the device that Windows does not document, which the compositor of the Windows App SDK asks for on Windows 10:
 * one tells the number of the batch of changes being built and of the last batch done, one takes an event to set whenever a commit is
 * done, and one opens the visual a shared visual handle stands for. Their names here say what they are seen to do; only the methods
 * that compositor calls are written, and every other one says so when called. */

static const GUID IID_device_batches = {0x28d6ad3d, 0xee2a, 0x4bcd, {0x94, 0x19, 0x7d, 0x54, 0x80, 0x04, 0x35, 0xb1}};
static const GUID IID_device_commits = {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};
static const GUID IID_device_shared = {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};

static void *device_batches_table[47], *device_commits_table[9], *device_shared_table[30];

/* A method nobody wrote, named by its interface and its place in the table. */
#define UNKNOWN(face, slot) \
	static HRESULT STDMETHODCALLTYPE face##_##slot(void *self) { return unimplemented(#face, "method " #slot); }
#define UNKNOWN8(face, a) \
	UNKNOWN(face, a##0) UNKNOWN(face, a##1) UNKNOWN(face, a##2) UNKNOWN(face, a##3) UNKNOWN(face, a##4) UNKNOWN(face, a##5) \
	UNKNOWN(face, a##6) UNKNOWN(face, a##7)
UNKNOWN8(device_batches, 0) UNKNOWN8(device_batches, 1) UNKNOWN8(device_batches, 2) UNKNOWN8(device_batches, 3)
UNKNOWN8(device_batches, 4) UNKNOWN8(device_batches, 5)
UNKNOWN8(device_commits, 0) UNKNOWN(device_commits, 8)
UNKNOWN8(device_shared, 0) UNKNOWN8(device_shared, 1) UNKNOWN8(device_shared, 2) UNKNOWN8(device_shared, 3)
#define SLOTS8(face, a) face##_##a##0, face##_##a##1, face##_##a##2, face##_##a##3, face##_##a##4, face##_##a##5, face##_##a##6, face##_##a##7

/* The batch being built, which the next commit hands over: the one after the last batch done. */
static HRESULT STDMETHODCALLTYPE device_batches_Building(void *iface, UINT *batch)
{
	if (!batch)
		return E_POINTER;
	EnterCriticalSection(&lock);
	*batch = dcomp_device_of(iface)->batch;
	LeaveCriticalSection(&lock);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE device_batches_Done(void *iface, UINT *batch)
{
	if (!batch)
		return E_POINTER;
	EnterCriticalSection(&lock);
	*batch = dcomp_device_of(iface)->batch - 1;
	LeaveCriticalSection(&lock);
	return S_OK;
}

/* The device keeps its own copy of the event, which a later call replaces and NULL takes away. */
static HRESULT STDMETHODCALLTYPE device_commits_SetCompletionEvent(void *iface, HANDLE event)
{
	struct dcomp_device *self = dcomp_device_of(iface);
	HANDLE copy = NULL, old;
	if (event && !DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
		return HRESULT_FROM_WIN32(GetLastError());
	EnterCriticalSection(&lock);
	old = self->completion;
	self->completion = copy;
	LeaveCriticalSection(&lock);
	if (old)
		CloseHandle(old);
	return S_OK;
}

/* A commit is done when it returns: the batch it handed over is the last one done, and the event says so. */
static void committed_batch(struct dcomp_device *self)
{
	EnterCriticalSection(&lock);
	++self->batch;
	if (self->completion)
		SetEvent(self->completion);
	LeaveCriticalSection(&lock);
}

/* What a device leaves behind. */
static void forget_device(struct dcomp_device *self)
{
	if (self->completion)
		CloseHandle(self->completion);
}

static void add_private_faces(struct dcomp_device *self)
{
	node_add(&self->node, &IID_device_batches, device_batches_table);
	node_add(&self->node, &IID_device_commits, device_commits_table);
	node_add(&self->node, &IID_device_shared, device_shared_table);
}

static void build_private_tables(void)
{
	void *batches[] = {SLOTS8(device_batches, 0), SLOTS8(device_batches, 1), SLOTS8(device_batches, 2), SLOTS8(device_batches, 3),
		SLOTS8(device_batches, 4), SLOTS8(device_batches, 5)};
	void *commits[] = {SLOTS8(device_commits, 0), device_commits_8};
	void *shared[] = {SLOTS8(device_shared, 0), SLOTS8(device_shared, 1), SLOTS8(device_shared, 2), SLOTS8(device_shared, 3)};
	CopyMemory(device_batches_table, batches, sizeof(device_batches_table));
	CopyMemory(device_commits_table, commits, sizeof(device_commits_table));
	CopyMemory(device_shared_table, shared, sizeof(device_shared_table));
	set_unknown(device_batches_table);
	set_unknown(device_commits_table);
	set_unknown(device_shared_table);
	device_batches_table[45] = device_batches_Done;
	device_batches_table[46] = device_batches_Building;
	device_commits_table[8] = device_commits_SetCompletionEvent;
}
