/* A synthetic host bridge helper. It notes its descriptors in drive_c/bridge-helper.log of the prefix it serves and one line on its error
   output. Then it echoes what comes on descriptor 3 until the client closes it. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int count, char **arguments)
{
	char descriptors[256] = "", path[4096], buffer[4096];
	DIR *listing = opendir("/proc/self/fd");
	if (count != 2 || !listing || getsid(0) != getpid() || !getcwd(path, sizeof(path)) || strcmp(path, "/"))
		return 1;
	for (struct dirent *entry; (entry = readdir(listing));)
		if (entry->d_name[0] != '.' && atoi(entry->d_name) != dirfd(listing))
			snprintf(descriptors + strlen(descriptors), sizeof(descriptors) - strlen(descriptors), " %.16s", entry->d_name);
	closedir(listing);
	snprintf(path, sizeof(path), "%s/drive_c/bridge-helper.log", arguments[1]);
	FILE *log = fopen(path, "a");
	if (!log)
		return 1;
	fprintf(log, "start%s\n", descriptors);
	fclose(log);
	fprintf(stderr, "echo helper\n");
	for (ssize_t got; (got = read(3, buffer, sizeof(buffer))) > 0;)
		for (ssize_t sent = 0, part; sent < got; sent += part)
			if ((part = write(3, buffer + sent, (size_t)(got - sent))) <= 0)
				return 1;
	return 0;
}
