#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>

// OLE drag and drop inside a program: a window registered with RegisterDragDrop hears DragEnter and Drop when DoDragDrop's source
// drops over it, and DragLeave when the source cancels; WindowFromPoint passes over a disabled window lying on top, as a drop does.
// PDF-XChange Editor moves pages by dragging their thumbnails; DoDragDrop cancelled at once, so nothing moved.

#define CHECK(code, condition) do { if (!(condition)) return code; } while (0)

static int same_guid(REFIID left, REFIID right)
{
	const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
	for (unsigned i = 0; i < sizeof(GUID); ++i) if (a[i] != b[i]) return 0;
	return 1;
}

static ULONG STDMETHODCALLTYPE add_ref(void *self) { (void)self; return 2; }
static ULONG STDMETHODCALLTYPE release(void *self) { (void)self; return 1; }

static LONG entered, dropped, left, checks;
static HRESULT finish;

static HRESULT STDMETHODCALLTYPE target_query(IDropTarget *self, REFIID iid, void **out)
{
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDropTarget)) { *out = self; return S_OK; }
	*out = 0;
	return E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE target_enter(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect)
{ (void)self; (void)data; (void)keys; (void)at; ++entered; *effect = DROPEFFECT_MOVE; return S_OK; }
static HRESULT STDMETHODCALLTYPE target_over(IDropTarget *self, DWORD keys, POINTL at, DWORD *effect)
{ (void)self; (void)keys; (void)at; *effect = DROPEFFECT_MOVE; return S_OK; }
static HRESULT STDMETHODCALLTYPE target_leave(IDropTarget *self) { (void)self; ++left; return S_OK; }
static HRESULT STDMETHODCALLTYPE target_drop(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect)
{ (void)self; (void)data; (void)keys; (void)at; ++dropped; *effect = DROPEFFECT_MOVE; return S_OK; }
static IDropTargetVtbl target_table = {target_query, (void *)add_ref, (void *)release, target_enter, target_over, target_leave, target_drop};

// The source goes on at its first check and then ends the drag as the test says: a drop, or a cancel.
static HRESULT STDMETHODCALLTYPE source_query(IDropSource *self, REFIID iid, void **out)
{
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDropSource)) { *out = self; return S_OK; }
	*out = 0;
	return E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE source_continue(IDropSource *self, BOOL escape, DWORD keys)
{ (void)self; (void)escape; (void)keys; return checks++ ? finish : S_OK; }
static HRESULT STDMETHODCALLTYPE source_feedback(IDropSource *self, DWORD effect) { (void)self; (void)effect; return DRAGDROP_S_USEDEFAULTCURSORS; }
static IDropSourceVtbl source_table = {source_query, (void *)add_ref, (void *)release, source_continue, source_feedback};

// The data is never looked at by these targets.
static HRESULT STDMETHODCALLTYPE data_query(IDataObject *self, REFIID iid, void **out)
{
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDataObject)) { *out = self; return S_OK; }
	*out = 0;
	return E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE data_none(void) { return E_NOTIMPL; }
static IDataObjectVtbl data_table = {data_query, (void *)add_ref, (void *)release, (void *)data_none, (void *)data_none, (void *)data_none,
	(void *)data_none, (void *)data_none, (void *)data_none, (void *)data_none, (void *)data_none, (void *)data_none};
