/* A synthetic host bridge helper: notes how it was started in drive_c/bridge-helper.log of the prefix it serves, then echoes what comes
   on descriptor 3 until the client closes it. */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

int main(void)
{
	static const char *const allowed[] = {"PATH=", "RAVEN_BRIDGE_FD=", "RAVEN_BRIDGE_PREFIX=", "RAVEN_BRIDGE_SESSION=", "HOME=", "USER=",
		"LOGNAME=", "LANG=", "XDG_RUNTIME_DIR=", "DBUS_SESSION_BUS_ADDRESS="};
	const char *prefix = getenv("RAVEN_BRIDGE_PREFIX"), *session = getenv("RAVEN_BRIDGE_SESSION"), *fd = getenv("RAVEN_BRIDGE_FD");
	char descriptors[256] = "", folder[256] = "", path[4096], foreign[128] = "clean";
	DIR *listing = opendir("/proc/self/fd");
	if (!prefix || !session || !fd || strcmp(fd, "3") || !listing)
		return 1;
	for (struct dirent *entry; (entry = readdir(listing));)
		if (entry->d_name[0] != '.' && atoi(entry->d_name) != dirfd(listing))
			snprintf(descriptors + strlen(descriptors), sizeof(descriptors) - strlen(descriptors), "%s%.16s", *descriptors ? "," : "", entry->d_name);
	closedir(listing);
	for (char **variable = environ; *variable; ++variable) {
		size_t index = 0;
		while (index < sizeof(allowed) / sizeof(*allowed) && strncmp(*variable, allowed[index], strlen(allowed[index])))
			++index;
		if (index == sizeof(allowed) / sizeof(*allowed))
			snprintf(foreign, sizeof(foreign), "%.*s", (int)strcspn(*variable, "="), *variable);
	}
	if (!getcwd(folder, sizeof(folder)))
		snprintf(folder, sizeof(folder), "?");
	snprintf(path, sizeof(path), "%s/drive_c/bridge-helper.log", prefix);
	FILE *log = fopen(path, "a");
	if (!log)
		return 1;
	fprintf(log, "start session=%s fds=%s cwd=%s env=%s\n", session, descriptors, folder, foreign);
	fclose(log);
	char buffer[4096];
	for (ssize_t count; (count = read(3, buffer, sizeof(buffer))) > 0;)
		for (ssize_t sent = 0, part; sent < count; sent += part)
			if ((part = write(3, buffer + sent, (size_t)(count - sent))) <= 0)
				return 1;
	return 0;
}
