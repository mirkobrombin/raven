/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: what runs on the machine and what is installed on it, with the methods that change it. */
#include "wmi.h"
#include <winsvc.h>
#include <winspool.h>
#include <winver.h>
#include <sddl.h>
#include <psapi.h>
#include <msi.h>

static const IID object_iid = {0xdc12a681, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

static const class_property service[] = {
	{L"AcceptPause", CIM_BOOLEAN}, {L"AcceptStop", CIM_BOOLEAN}, {L"Caption", CIM_STRING}, {L"CreationClassName", CIM_STRING}, {L"DelayedAutoStart", CIM_BOOLEAN},
	{L"Description", CIM_STRING}, {L"DesktopInteract", CIM_BOOLEAN}, {L"DisplayName", CIM_STRING}, {L"ErrorControl", CIM_STRING}, {L"ExitCode", CIM_UINT32},
	{L"Name", CIM_STRING, TRUE}, {L"PathName", CIM_STRING}, {L"ProcessId", CIM_UINT32}, {L"ServiceSpecificExitCode", CIM_UINT32}, {L"ServiceType", CIM_STRING},
	{L"Started", CIM_BOOLEAN}, {L"StartMode", CIM_STRING}, {L"StartName", CIM_STRING}, {L"State", CIM_STRING}, {L"Status", CIM_STRING}, {L"SystemName", CIM_STRING},
	{L"TagId", CIM_UINT32},
};
static const class_property account[] = {
	{L"AccountType", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"Disabled", CIM_BOOLEAN}, {L"Domain", CIM_STRING, TRUE},
	{L"FullName", CIM_STRING}, {L"LocalAccount", CIM_BOOLEAN}, {L"Lockout", CIM_BOOLEAN}, {L"Name", CIM_STRING, TRUE}, {L"PasswordChangeable", CIM_BOOLEAN},
	{L"PasswordExpires", CIM_BOOLEAN}, {L"PasswordRequired", CIM_BOOLEAN}, {L"SID", CIM_STRING}, {L"SIDType", CIM_UINT8}, {L"Status", CIM_STRING},
};
static const class_property identity[] = {
	{L"AccountName", CIM_STRING}, {L"BinaryRepresentation", CIM_UINT8 | CIM_FLAG_ARRAY}, {L"ReferencedDomainName", CIM_STRING}, {L"SID", CIM_STRING, TRUE},
	{L"SidLength", CIM_UINT32},
};
static const class_property profile[] = {
	{L"LastUseTime", CIM_DATETIME}, {L"Loaded", CIM_BOOLEAN}, {L"LocalPath", CIM_STRING}, {L"SID", CIM_STRING, TRUE}, {L"Special", CIM_BOOLEAN}, {L"Status", CIM_UINT32},
};
static const class_property page_file[] = {
	{L"AllocatedBaseSize", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"CurrentUsage", CIM_UINT32}, {L"Description", CIM_STRING}, {L"Name", CIM_STRING, TRUE},
	{L"PeakUsage", CIM_UINT32}, {L"TempPageFile", CIM_BOOLEAN},
};
static const class_property printer[] = {
	{L"Attributes", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"Comment", CIM_STRING}, {L"Default", CIM_BOOLEAN}, {L"DeviceID", CIM_STRING, TRUE},
	{L"DriverName", CIM_STRING}, {L"HorizontalResolution", CIM_UINT32}, {L"JobCountSinceLastReset", CIM_UINT32}, {L"Local", CIM_BOOLEAN}, {L"Location", CIM_STRING},
	{L"Name", CIM_STRING}, {L"Network", CIM_BOOLEAN}, {L"PortName", CIM_STRING}, {L"PrinterState", CIM_UINT32}, {L"PrinterStatus", CIM_UINT16},
	{L"PrintProcessor", CIM_STRING}, {L"Shared", CIM_BOOLEAN}, {L"ShareName", CIM_STRING}, {L"VerticalResolution", CIM_UINT32}, {L"WorkOffline", CIM_BOOLEAN},
};
static const class_property hot_fix[] = {
	{L"Caption", CIM_STRING}, {L"CSName", CIM_STRING}, {L"Description", CIM_STRING}, {L"HotFixID", CIM_STRING, TRUE}, {L"InstalledBy", CIM_STRING},
	{L"InstalledOn", CIM_STRING}, {L"ServicePackInEffect", CIM_STRING},
};
static const class_property clock[] = {
	{L"Day", CIM_UINT32}, {L"DayOfWeek", CIM_UINT32}, {L"Hour", CIM_UINT32}, {L"Milliseconds", CIM_UINT32}, {L"Minute", CIM_UINT32}, {L"Month", CIM_UINT32},
	{L"Quarter", CIM_UINT32}, {L"Second", CIM_UINT32}, {L"WeekInMonth", CIM_UINT32}, {L"Year", CIM_UINT32},
};
static const class_property time_zone[] = {
	{L"Bias", CIM_SINT32}, {L"Caption", CIM_STRING}, {L"DaylightBias", CIM_SINT32}, {L"DaylightName", CIM_STRING}, {L"Description", CIM_STRING},
	{L"StandardBias", CIM_UINT32}, {L"StandardName", CIM_STRING, TRUE},
};
static const class_property environment[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"Name", CIM_STRING, TRUE}, {L"Status", CIM_STRING}, {L"SystemVariable", CIM_BOOLEAN},
	{L"UserName", CIM_STRING, TRUE}, {L"VariableValue", CIM_STRING},
};
static const class_property startup[] = {
	{L"Caption", CIM_STRING}, {L"Command", CIM_STRING, TRUE}, {L"Description", CIM_STRING}, {L"Location", CIM_STRING, TRUE}, {L"Name", CIM_STRING, TRUE},
	{L"User", CIM_STRING, TRUE}, {L"UserSID", CIM_STRING},
};
static const class_property product[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"HelpLink", CIM_STRING}, {L"IdentifyingNumber", CIM_STRING, TRUE}, {L"InstallDate", CIM_STRING},
	{L"InstallLocation", CIM_STRING}, {L"InstallSource", CIM_STRING}, {L"InstallState", CIM_SINT16}, {L"Language", CIM_STRING}, {L"LocalPackage", CIM_STRING},
	{L"Name", CIM_STRING, TRUE}, {L"PackageCode", CIM_STRING}, {L"PackageName", CIM_STRING}, {L"ProductID", CIM_STRING}, {L"RegCompany", CIM_STRING},
	{L"RegOwner", CIM_STRING}, {L"URLInfoAbout", CIM_STRING}, {L"URLUpdateInfo", CIM_STRING}, {L"Vendor", CIM_STRING}, {L"Version", CIM_STRING, TRUE},
};
static const class_property assessment[] = {
	{L"CPUScore", CIM_REAL32}, {L"D3DScore", CIM_REAL32}, {L"DiskScore", CIM_REAL32}, {L"GraphicsScore", CIM_REAL32}, {L"MemoryScore", CIM_REAL32},
	{L"TimeTaken", CIM_STRING, TRUE}, {L"WinSATAssessmentState", CIM_UINT32}, {L"WinSPRLevel", CIM_REAL32},
};
static const class_property licence[] = {
	{L"ApplicationId", CIM_STRING}, {L"Description", CIM_STRING}, {L"ID", CIM_STRING, TRUE}, {L"LicenseIsAddon", CIM_BOOLEAN}, {L"LicenseStatus", CIM_UINT32},
	{L"Name", CIM_STRING}, {L"PartialProductKey", CIM_STRING},
};
static const class_property protection[] = {
	{L"displayName", CIM_STRING}, {L"instanceGuid", CIM_STRING, TRUE}, {L"pathToSignedProductExe", CIM_STRING}, {L"pathToSignedReportingExe", CIM_STRING},
	{L"productState", CIM_UINT32}, {L"timestamp", CIM_STRING},
};

/* The class every method answers with alone: how it went. */
static const class_property return_value[] = {{L"ReturnValue", CIM_UINT32}};
static const class_schema result = {L"__PARAMETERS", PROPERTIES(return_value)};

static HRESULT answer(class_object *out, DWORD value)
{
	put_number(out, L"ReturnValue", value);
	return S_OK;
}

/* ---- services and drivers ---- */

enum { DRIVERS = SERVICE_KERNEL_DRIVER | SERVICE_FILE_SYSTEM_DRIVER };
