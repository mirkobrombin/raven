#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <combaseapi.h>

// RoGetAgileReference as Microsoft documents it: the reference is taken for one interface of an object and resolved to any interface the
// object has, from any thread; options other than the two defined ones, an interface the object lacks and an object that will not be
// marshalled are refused. The exit code names the first check that failed.

static const IID iid_counter = {0x5c1e3a70, 0x2b4d, 0x4f61, {0x9a, 0x0e, 0x31, 0x7d, 0x52, 0xc4, 0x8b, 0x16}};
static const IID iid_absent = {0x5c1e3a71, 0x2b4d, 0x4f61, {0x9a, 0x0e, 0x31, 0x7d, 0x52, 0xc4, 0x8b, 0x16}};

struct counter {
	const struct counter_table *table;
	LONG refs;
	BOOL unmarshalable;
};

struct counter_table {
	HRESULT (WINAPI *query)(struct counter *, REFIID, void **);
	ULONG (WINAPI *add)(struct counter *);
	ULONG (WINAPI *release)(struct counter *);
	int (WINAPI *value)(struct counter *);
};

static HRESULT WINAPI counter_query(struct counter *self, REFIID iid, void **out)
{
	if (InlineIsEqualGUID(iid, &IID_IUnknown) || InlineIsEqualGUID(iid, &iid_counter) ||
		(self->unmarshalable && InlineIsEqualGUID(iid, &IID_INoMarshal))) {
		*out = self;
		InterlockedIncrement(&self->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI counter_add(struct counter *self) { return InterlockedIncrement(&self->refs); }
static ULONG WINAPI counter_release(struct counter *self) { return InterlockedDecrement(&self->refs); }
static int WINAPI counter_value(struct counter *self) { return 42; }
static const struct counter_table counter_table = {counter_query, counter_add, counter_release, counter_value};

static IAgileReference *shared;
static HRESULT resolved, missing;
static int seen;

static DWORD WINAPI other_thread(void *parameter)
{
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	struct counter *found = NULL;
	void *absent = (void *)1;
	if (SUCCEEDED(resolved = IAgileReference_Resolve(shared, &iid_counter, (void **)&found)) && found) {
		seen = found->table->value(found);
		found->table->release(found);
	}
	missing = IAgileReference_Resolve(shared, &iid_absent, &absent);
	if (absent)
		missing = E_UNEXPECTED;
	CoUninitialize();
	return 0;
}

int raven_entry(void)
{
	struct counter counter = {&counter_table, 1, FALSE}, sealed = {&counter_table, 1, TRUE};
	IAgileReference *reference = NULL;
	if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)))
		return 1;
	if (RoGetAgileReference(AGILEREFERENCE_DEFAULT, &iid_counter, (IUnknown *)&counter, &shared) != S_OK || !shared)
		return 2;
	HANDLE thread = CreateThread(NULL, 0, other_thread, NULL, 0, NULL);
	if (!thread || WaitForSingleObject(thread, 10000) != WAIT_OBJECT_0)
		return 3;
	if (resolved != S_OK || seen != 42)
		return 4;
	if (missing != E_NOINTERFACE)
		return 5;
	// The reference is an object of its own, with IAgileReference among its interfaces.
	if (IAgileReference_QueryInterface(shared, &IID_IAgileReference, (void **)&reference) != S_OK || !reference)
		return 6;
	IAgileReference_Release(reference);
	IAgileReference_Release(shared);
	if (RoGetAgileReference(AGILEREFERENCE_DELAYEDMARSHAL, &IID_IUnknown, (IUnknown *)&counter, &reference) != S_OK || !reference)
		return 7;
	IAgileReference_Release(reference);
	if (RoGetAgileReference((enum AgileReferenceOptions)2, &iid_counter, (IUnknown *)&counter, &reference) != E_INVALIDARG)
		return 8;
	if (RoGetAgileReference(AGILEREFERENCE_DEFAULT, &iid_absent, (IUnknown *)&counter, &reference) != E_NOINTERFACE)
		return 9;
	if (RoGetAgileReference(AGILEREFERENCE_DEFAULT, &iid_counter, (IUnknown *)&sealed, &reference) != CO_E_NOT_SUPPORTED)
		return 10;
	CoUninitialize();
	return 0;
}
