#define BluetoothSdpGetElementData undecorated_get_element_data
#define BluetoothSdpGetString undecorated_get_string
#include <winsock2.h>
#include <windows.h>
#include <bthsdpdef.h>
#include <bluetoothapis.h>
#include <tbs.h>
#include <winusb.h>
#undef BluetoothSdpGetElementData
#undef BluetoothSdpGetString

/* What programs learn about a Bluetooth radio, USB devices without a driver and a security chip on a computer that has none, and the
 * records and descriptors they read without any. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

typedef DWORD (WINAPI *get_string)(LPBYTE, ULONG, const PSDP_STRING_TYPE_DATA, USHORT, PWCHAR, PULONG);

static int check_bluetooth(void)
{
	/* The languages (English, UTF-8, from 0x100 on), the class 0x1101 and the name "Raven". */
	static BYTE record[] = {0x35, 0x20, 0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x01, 0x09, 0x00, 0x06, 0x35, 0x09, 0x09, 0x65, 0x6e, 0x09, 0x00, 0x6a,
		0x09, 0x01, 0x00, 0x09, 0x01, 0x00, 0x25, 0x05, 'R', 'a', 'v', 'e', 'n'};
	BLUETOOTH_FIND_RADIO_PARAMS radios = {sizeof radios};
	BLUETOOTH_DEVICE_SEARCH_PARAMS devices = {sizeof devices};
	static BLUETOOTH_DEVICE_INFO device = {sizeof device};
	HBLUETOOTH_CONTAINER_ELEMENT place = NULL;
	const HMODULE newer = LoadLibraryW(L"bluetoothapis.dll"), older = LoadLibraryW(L"bthprops.cpl");
	const get_string text = (get_string)(void *)GetProcAddress(newer, "BluetoothSdpGetString");
	SDP_ELEMENT_DATA value, part;
	WCHAR name[16];
	ULONG length = 3;
	HANDLE radio;

	CHECK(newer && older && text && GetProcAddress(older, "BluetoothSdpGetString"));
	CHECK(!BluetoothFindFirstRadio(&radios, &radio) && GetLastError() == ERROR_NO_MORE_ITEMS);
	CHECK(!BluetoothFindFirstDevice(&devices, &device) && GetLastError() == ERROR_NO_MORE_ITEMS);
	CHECK(BluetoothGetDeviceInfo(NULL, &device) == ERROR_NOT_FOUND && !BluetoothIsConnectable(NULL));
	CHECK(BluetoothSdpGetAttributeValue(record, sizeof record, 1, &value) == ERROR_SUCCESS && value.type == SDP_TYPE_SEQUENCE);
	CHECK(BluetoothSdpGetContainerElementData(value.data.sequence.value, value.data.sequence.length, &place, &part) == ERROR_SUCCESS);
	CHECK(part.specificType == SDP_ST_UUID16 && part.data.uuid16 == 0x1101);
	CHECK(BluetoothSdpGetContainerElementData(value.data.sequence.value, value.data.sequence.length, &place, &part) == ERROR_NO_MORE_ITEMS);
	CHECK(BluetoothSdpGetAttributeValue(record, sizeof record, 9, &value) == ERROR_FILE_NOT_FOUND);
	CHECK(BluetoothSdpGetAttributeValue(record, sizeof record - 1, 1, &value) == ERROR_INVALID_PARAMETER);
	CHECK(text(record, sizeof record, NULL, 0, name, &length) == ERROR_MORE_DATA && length == 6);
	CHECK(text(record, sizeof record, NULL, 0, name, &length) == ERROR_SUCCESS && !lstrcmpW(name, L"Raven"));
	return 0;
}

static int check_usb(void)
{
	/* A configuration with two interfaces: 0 for storage and 1 for a class of its own, each with an endpoint. */
	static BYTE bytes[] = {9, 2, 41, 0, 2, 1, 0, 0x80, 50, 9, 4, 0, 0, 1, 8, 6, 80, 0, 7, 5, 0x81, 2, 0, 2, 0, 9, 4, 1, 0, 1, 0xff, 1, 2, 0, 7, 5, 2, 2, 0, 2, 0};
	const PUSB_CONFIGURATION_DESCRIPTOR configuration = (PUSB_CONFIGURATION_DESCRIPTOR)bytes;
	WINUSB_INTERFACE_HANDLE usb = bytes;
	const HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	PUSB_INTERFACE_DESCRIPTOR found;

	CHECK(!WinUsb_Initialize(INVALID_HANDLE_VALUE, &usb) && !usb);
	CHECK(!WinUsb_Initialize(event, &usb) && GetLastError() == ERROR_INVALID_FUNCTION);
	CHECK(!WinUsb_Free(NULL) && GetLastError() == ERROR_INVALID_HANDLE);
	found = WinUsb_ParseConfigurationDescriptor(configuration, bytes, -1, -1, 0xff, -1, -1);
	CHECK(found && found->bInterfaceNumber == 1);
	CHECK((BYTE *)WinUsb_ParseDescriptors(bytes, sizeof bytes, found, USB_ENDPOINT_DESCRIPTOR_TYPE) == bytes + 34);
	CHECK(!WinUsb_ParseConfigurationDescriptor(configuration, bytes, 2, -1, -1, -1, -1));
	return 0;
}

static int check_chip(void)
{
	TBS_CONTEXT_PARAMS parameters = {TBS_CONTEXT_VERSION_ONE};
	TBS_HCONTEXT context = &parameters;
	BYTE info[16];

	CHECK(Tbsi_Context_Create(&parameters, &context) == (TBS_RESULT)TBS_E_TPM_NOT_FOUND && !context);
	CHECK(Tbsi_GetDeviceInfo(sizeof info, info) == (TBS_RESULT)TBS_E_TPM_NOT_FOUND);
	return 0;
}

int raven_entry(void)
{
	int line = check_bluetooth();

	if (!line)
		line = check_usb();
	return line ? line : check_chip();
}
