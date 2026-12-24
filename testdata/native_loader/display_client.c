/* Checks the display enumeration answers and returns 0, or the number of the first failing check. */
#include <stddef.h>
#include <windows.h>

/* One path from the desktop to one monitor, and what is known of each end. */
static int display_configuration(const DEVMODEW *mode)
{
	DISPLAYCONFIG_PATH_INFO path;
	DISPLAYCONFIG_MODE_INFO modes[2];
	UINT32 paths = 7, count = 7;
	DISPLAYCONFIG_TOPOLOGY_ID topology = 0;
	if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &count) || paths != 1 || count != 2)
		return 1;
	if (GetDisplayConfigBufferSizes(0, &paths, &count) != ERROR_INVALID_PARAMETER)
		return 2;
	count = 1;
	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, &path, &count, modes, NULL) != ERROR_INSUFFICIENT_BUFFER)
		return 3;
	count = 2;
	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, &path, &count, modes, NULL) || paths != 1 || count != 2)
		return 4;
	if (!(path.flags & DISPLAYCONFIG_PATH_ACTIVE) || !path.targetInfo.targetAvailable || path.sourceInfo.modeInfoIdx > 1 || path.targetInfo.modeInfoIdx > 1)
		return 5;
	const DISPLAYCONFIG_MODE_INFO *source = &modes[path.sourceInfo.modeInfoIdx], *target = &modes[path.targetInfo.modeInfoIdx];
	if (source->infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE || source->sourceMode.width != mode->dmPelsWidth || source->sourceMode.height != mode->dmPelsHeight)
		return 6;
	if (target->infoType != DISPLAYCONFIG_MODE_INFO_TYPE_TARGET || target->targetMode.targetVideoSignalInfo.activeSize.cx != mode->dmPelsWidth ||
		target->targetMode.targetVideoSignalInfo.vSyncFreq.Numerator != mode->dmDisplayFrequency * target->targetMode.targetVideoSignalInfo.vSyncFreq.Denominator)
		return 7;
	if (QueryDisplayConfig(QDC_DATABASE_CURRENT, &paths, &path, &count, modes, &topology) || topology != DISPLAYCONFIG_TOPOLOGY_INTERNAL)
		return 8;
	DISPLAYCONFIG_SOURCE_DEVICE_NAME name;
	name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
	name.header.size = sizeof name;
	name.header.adapterId = path.sourceInfo.adapterId;
	name.header.id = path.sourceInfo.id;
	if (DisplayConfigGetDeviceInfo(&name.header) || lstrcmpW(name.viewGdiDeviceName, L"\\\\.\\DISPLAY1"))
		return 9;
	DISPLAYCONFIG_TARGET_DEVICE_NAME monitor;
	monitor.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
	monitor.header.size = sizeof monitor;
	monitor.header.adapterId = path.targetInfo.adapterId;
	monitor.header.id = path.targetInfo.id;
	if (DisplayConfigGetDeviceInfo(&monitor.header) || !monitor.monitorFriendlyDeviceName[0] || !monitor.monitorDevicePath[0])
		return 10;
	name.header.size = 24;
	if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_INVALID_PARAMETER)
		return 11;
	name.header.size = sizeof name;
	++name.header.adapterId.LowPart;
	return DisplayConfigGetDeviceInfo(&name.header) == ERROR_GEN_FAILURE ? 0 : 12;
}

unsigned int raven_entry(void)
{
	DEVMODEW mode;
	for (unsigned index = 0; index < sizeof mode; ++index)
		((char *)&mode)[index] = 0;
	mode.dmSize = sizeof mode;
	if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &mode))
		return 1;
	if (mode.dmBitsPerPel != 32 || mode.dmPelsWidth == 0 || mode.dmPelsHeight == 0 || mode.dmDisplayFrequency == 0)
		return 2;
	if ((mode.dmFields & (DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY)) != (DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY))
		return 3;
	if (mode.dmPelsWidth != (DWORD)GetSystemMetrics(SM_CXSCREEN) || mode.dmPelsHeight != (DWORD)GetSystemMetrics(SM_CYSCREEN))
		return 4;
	DEVMODEW listed = mode;
	if (!EnumDisplaySettingsW(L"\\\\.\\DISPLAY1", 0, &listed) || listed.dmPelsWidth != mode.dmPelsWidth)
		return 5;
	if (EnumDisplaySettingsW(NULL, 1, &listed))
		return 6;
	if (EnumDisplaySettingsW(L"\\\\.\\DISPLAY9", 0, &listed))
		return 7;
	const int configuration = display_configuration(&mode);
	if (configuration)
		return 20 + configuration;
	/* A mode asked for with dmSize left at zero, as a program that never set it does: still filled in, dmSize set to the fields given. */
	DEVMODEW unsized = listed;
	unsized.dmSize = 0;
	if (!EnumDisplaySettingsW(L"\\\\.\\DISPLAY1", ENUM_REGISTRY_SETTINGS, &unsized) || unsized.dmPelsWidth != mode.dmPelsWidth ||
		unsized.dmSize != offsetof(DEVMODEW, dmICMMethod))
		return 9;
	DEVMODEA narrow;
	for (unsigned int index = 0; index < sizeof narrow; ++index)
		((char *)&narrow)[index] = 0;
	if (!EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &narrow) || narrow.dmPelsWidth != mode.dmPelsWidth || narrow.dmSize != offsetof(DEVMODEA, dmICMMethod))
		return 10;
	return 0;
}
