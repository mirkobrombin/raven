#include <windows.h>

/* The version a setup program reads: its manifest declares Windows 10. The test runs it under the names of the .NET Framework's setups
   and checks the major and minor version, returned as major * 100 + minor. */
int raven_entry(void)
{
	OSVERSIONINFOA version = {sizeof version};
	if (!GetVersionExA(&version))
		return 1;
	return (int)(version.dwMajorVersion * 100 + version.dwMinorVersion);
}
