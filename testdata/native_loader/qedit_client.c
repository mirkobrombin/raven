/* The pictures of a film of one second, 64x48 at 10 pictures a second, whose path is the last word of the command line, taken out of a filter
 * graph by the sample grabber of qedit.dll. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <dshow.h>
#include <qedit.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, BYTES = 64 * 48 * 3 };

DEFINE_GUID(CLSID_NullRenderer, 0xc1f400a4, 0x3f08, 0x11d3, 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37);

/* ---- what hears of the pictures ---- */

static LONG pictures, wrong;
static double last_time;

static HRESULT WINAPI heard_query(ISampleGrabberCB *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_ISampleGrabberCB) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI heard_reference(ISampleGrabberCB *self) { return (void)self, 2; }

static HRESULT WINAPI heard_sample(ISampleGrabberCB *self, double time, IMediaSample *sample)
{
	(void)self, (void)time;
	wrong += IMediaSample_GetActualDataLength(sample) != BYTES;
	++pictures;
	return S_OK;
}

/* White is on the left and blue on the right of the upper lines, which come last. */
static HRESULT WINAPI heard_buffer(ISampleGrabberCB *self, double time, BYTE *bytes, LONG size)
{
	const BYTE *const top = bytes + 47 * 64 * 3;
	(void)self;
	wrong += size != BYTES || top[9] < 0x90 || top[11] < 0x90 || top[61 * 3] < 0x60 || top[61 * 3 + 2] > 0x60 || (pictures && time <= last_time);
	last_time = time;
	++pictures;
	return S_OK;
}

static ISampleGrabberCBVtbl heard_table = {heard_query, heard_reference, heard_reference, heard_sample, heard_buffer};
static ISampleGrabberCB heard = {&heard_table};

/* ---- the graph ---- */

static IGraphBuilder *graph;
static IBaseFilter *filter;
static ISampleGrabber *grabber;

static IPin *pin_of(IBaseFilter *of, PIN_DIRECTION wanted)
{
	IEnumPins *pins;
	IPin *pin;
	if (IBaseFilter_EnumPins(of, &pins) != S_OK)
		return NULL;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		IPin_QueryDirection(pin, &direction);
		if (direction == wanted)
			break;
		IPin_Release(pin);
		pin = NULL;
	}
	IEnumPins_Release(pins);
	return pin;
}
