/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Three interfaces of the device that Windows does not document, which the compositor of the Windows App SDK asks for on Windows 10:
 * one tells the number of the batch of changes being built and of the last batch done, one takes an event to set whenever a commit is
 * done, and one opens what a shared handle stands for: its visual, or the target whose root is that visual's content. A fourth, on every visual, sets its size along each axis and the
 * part of its parent's size it takes, and takes the number of the sink its input goes to. Their names here say what they are seen to do; only the methods that compositor calls are
 * written, and every other one says so when called. */

static const GUID IID_device_batches = {0x28d6ad3d, 0xee2a, 0x4bcd, {0x94, 0x19, 0x7d, 0x54, 0x80, 0x04, 0x35, 0xb1}};
static const GUID IID_device_commits = {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};
static const GUID IID_device_shared = {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};
static const GUID IID_visual_sizes = {0x2c4eef28, 0x1bc0, 0x4736, {0xb7, 0xdd, 0xb6, 0x26, 0x92, 0xf9, 0xbd, 0x67}};

/* The visual interface has at least 42 places: the last four written here are its last ones that compositor calls. */
static void *device_batches_table[47], *device_commits_table[9], *device_shared_table[30], *visual_sizes_table[42], *shared_target_table[4];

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
UNKNOWN8(visual_sizes, 0) UNKNOWN8(visual_sizes, 1) UNKNOWN8(visual_sizes, 2) UNKNOWN8(visual_sizes, 3) UNKNOWN8(visual_sizes, 4)
UNKNOWN(visual_sizes, 50) UNKNOWN(visual_sizes, 51)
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

/* The visuals opened from shared handles: each keeps its own copy of the handle, and lives as long as the device that opened it. */
struct shared_visual {
	struct shared_visual *next;
	HANDLE handle;
	struct visual *visual;
	struct dcomp_device *device;
};
static struct shared_visual *shared_visuals;

/* kernelbase's CompareObjectHandles, which no import library has. */
static BOOL same_object(HANDLE first, HANDLE second)
{
	typedef BOOL (WINAPI *compare_handles)(HANDLE, HANDLE);
	static compare_handles compare;
	if (!compare && !(compare = (compare_handles)GetProcAddress(LoadLibraryW(L"kernelbase.dll"), "CompareObjectHandles")))
		return first == second;
	return compare(first, second);
}

/* The target a shared handle stands for: its root goes inside the shared visual, after what else that visual holds. The root may be
 * another compositor's, which then shows in the windows of the shared visual's: the targets are kept in a list under the lock. */
struct shared_target {
	struct node node;
	struct shared_target *next;
	struct visual *host;
	struct visual *root;
};
static struct shared_target *shared_targets;

static void shared_target_destroy(struct node *node)
{
	struct shared_target *self = CONTAINING_RECORD(node, struct shared_target, node), **link;
	EnterCriticalSection(&lock);
	for (link = &shared_targets; *link; link = &(*link)->next)
		if (*link == self) {
			*link = self->next;
			break;
		}
	LeaveCriticalSection(&lock);
	node_release(self->root ? &self->root->node : NULL);
	node_release(&self->host->node);
}

/* A commit shows in the windows of the compositors that host the committing one's visuals through a shared target too, as one
 * compositor draws them all. */
static void show_hosts(struct compositor *compositor)
{
	struct compositor *hosts[8];
	struct shared_target *target;
	UINT count = 0, index;
	EnterCriticalSection(&lock);
	for (target = shared_targets; target; target = target->next) {
		struct compositor *host = target->host->compositor;
		if (!target->root || target->root->compositor != compositor || host == compositor || !host->committed)
			continue;
		for (index = 0; index < count && hosts[index] != host; ++index)
			;
		if (index == count && count < ARRAYSIZE(hosts)) {
			node_addref(&host->node);
			hosts[count++] = host;
		}
	}
	LeaveCriticalSection(&lock);
	for (index = 0; index < count; ++index) {
		show(hosts[index], FALSE);
		node_release(&hosts[index]->node);
	}
}

static HRESULT STDMETHODCALLTYPE shared_target_SetRoot(void *iface, void *visual)
{
	struct shared_target *self = CONTAINING_RECORD(node_of(iface), struct shared_target, node);
	struct visual *root = dcomp_visual(visual);
	void *children = &self->host->children->node.faces[0];
	HRESULT hr;
	if (visual && !root)
		return E_INVALIDARG;
	if (self->root) {
		collection_Remove(children, winrt_face(self->root));
		node_release(&self->root->node);
		self->root = NULL;
	}
	if (root) {
		if (FAILED(hr = collection_insert(self->host->children, winrt_face(root), self->host->children->count)))
			return hr;
		node_addref(&root->node);
		self->root = root;
	}
	return S_OK;
}

static HRESULT open_shared_target(struct visual *host, void **out)
{
	struct shared_target *self;
	HRESULT hr;
	if (!(self = ALLOC(sizeof(*self))))
		return E_OUTOFMEMORY;
	node_init(&self->node, L"Windows.UI.Composition.SharedTarget", shared_target_destroy);
	node_add(&self->node, &IID_IDCompositionTarget, shared_target_table);
	node_addref(&host->node);
	self->host = host;
	EnterCriticalSection(&lock);
	self->next = shared_targets;
	shared_targets = self;
	LeaveCriticalSection(&lock);
	hr = hand_out(&self->node, &IID_IDCompositionTarget, out);
	node_release(&self->node);
	return hr;
}

static HRESULT STDMETHODCALLTYPE device_shared_Open(void *iface, HANDLE handle, REFIID iid, void **out)
{
	struct dcomp_device *self = dcomp_device_of(iface);
	struct shared_visual *entry;
	struct visual *visual = NULL;
	void *made;
	HRESULT hr;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!handle)
		return E_INVALIDARG;
	EnterCriticalSection(&lock);
	for (entry = shared_visuals; entry && !visual; entry = entry->next)
		if (same_object(entry->handle, handle)) {
			visual = entry->visual;
			node_addref(&visual->node);
		}
	LeaveCriticalSection(&lock);
	if (!visual) {
		if (!(entry = ALLOC(sizeof(*entry))))
			return E_OUTOFMEMORY;
		if (!DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &entry->handle, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
			FREE(entry);
			return HRESULT_FROM_WIN32(GetLastError());
		}
		if (FAILED(hr = dcomp_device_CreateVisual(iface, &made))) {
			CloseHandle(entry->handle);
			FREE(entry);
			return hr;
		}
		visual = dcomp_visual(made);
		entry->visual = visual;
		entry->device = self;
		node_addref(&visual->node);
		EnterCriticalSection(&lock);
		entry->next = shared_visuals;
		shared_visuals = entry;
		LeaveCriticalSection(&lock);
	}
	hr = IsEqualIID(iid, &IID_IDCompositionTarget) ? open_shared_target(visual, out) : hand_out(&visual->node, iid, out);
	node_release(&visual->node);
	return hr;
}

/* What a device leaves behind: its event and the shared visuals it opened. */
static void forget_device(struct dcomp_device *self)
{
	struct shared_visual **link = &shared_visuals, *entry, *gone = NULL;
	EnterCriticalSection(&lock);
	while ((entry = *link))
		if (entry->device == self) {
			*link = entry->next;
			entry->next = gone;
			gone = entry;
		} else
			link = &entry->next;
	LeaveCriticalSection(&lock);
	while ((entry = gone)) {
		gone = entry->next;
		CloseHandle(entry->handle);
		node_release(&entry->visual->node);
		FREE(entry);
	}
	if (self->completion)
		CloseHandle(self->completion);
}

/* The size along each axis is the visual's Size; the relative size is the part of its parent's size added to it when drawn. */
#define VISUAL_SIZE(name, field) \
	static HRESULT STDMETHODCALLTYPE visual_sizes_##name(void *iface, float value) \
	{ \
		struct visual *self = (struct visual *)node_of(iface); \
		EnterCriticalSection(&lock); \
		self->field = value; \
		LeaveCriticalSection(&lock); \
		changed(self->compositor); \
		return S_OK; \
	}
VISUAL_SIZE(SizeX, size.X)
VISUAL_SIZE(SizeY, size.Y)
VISUAL_SIZE(RelativeSizeX, relative_size.X)
VISUAL_SIZE(RelativeSizeY, relative_size.Y)

/* The sink the visual's input goes to is a number the input layer chose, which the visual keeps. */
static HRESULT STDMETHODCALLTYPE visual_sizes_SetInputSink(void *iface, UINT64 sink)
{
	struct visual *self = (struct visual *)node_of(iface);
	EnterCriticalSection(&lock);
	self->input_sink = sink;
	LeaveCriticalSection(&lock);
	return S_OK;
}

static void add_visual_sizes(struct visual *self)
{
	node_add(&self->node, &IID_visual_sizes, visual_sizes_table);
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
	void *sizes[] = {SLOTS8(visual_sizes, 0), SLOTS8(visual_sizes, 1), SLOTS8(visual_sizes, 2), SLOTS8(visual_sizes, 3),
		SLOTS8(visual_sizes, 4), visual_sizes_50, visual_sizes_51};
	_Static_assert(sizeof(batches) >= sizeof(device_batches_table) && sizeof(commits) >= sizeof(device_commits_table) &&
		sizeof(shared) >= sizeof(device_shared_table) && sizeof(sizes) >= sizeof(visual_sizes_table), "a table copies past its slots");
	CopyMemory(visual_sizes_table, sizes, sizeof(visual_sizes_table));
	set_unknown(device_batches_table);
	set_unknown(device_commits_table);
	set_unknown(device_shared_table);
	set_unknown(visual_sizes_table);
	visual_sizes_table[35] = visual_sizes_SetInputSink;
	visual_sizes_table[36] = visual_sizes_SizeX;
	visual_sizes_table[37] = visual_sizes_SizeY;
	visual_sizes_table[40] = visual_sizes_RelativeSizeX;
	visual_sizes_table[41] = visual_sizes_RelativeSizeY;
	device_batches_table[45] = device_batches_Done;
	device_batches_table[46] = device_batches_Building;
	device_commits_table[8] = device_commits_SetCompletionEvent;
	device_shared_table[29] = device_shared_Open;
	set_unknown(shared_target_table);
	shared_target_table[3] = shared_target_SetRoot;
}
