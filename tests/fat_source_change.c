#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int source_open_count;

static void replace_source(const char *path)
{
	const char *source = getenv("PARTCLONE_TEST_SOURCE");
	const char *replacement = getenv("PARTCLONE_TEST_REPLACEMENT");

	if (!source || strcmp(path, source) != 0)
		return;
	source_open_count++;
	if (source_open_count == 3) {
		if (!replacement || rename(replacement, source) != 0)
			_exit(125);
	}
}

int open(const char *path, int flags, ...)
{
	static int (*real_open)(const char *, int, ...);
	mode_t mode = 0;

	replace_source(path);
	if (!real_open)
		real_open = dlsym(RTLD_NEXT, "open");
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		va_end(ap);
	}
	return real_open(path, flags, mode);
}

int open64(const char *path, int flags, ...)
{
	static int (*real_open64)(const char *, int, ...);
	mode_t mode = 0;

	replace_source(path);
	if (!real_open64)
		real_open64 = dlsym(RTLD_NEXT, "open64");
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		va_end(ap);
	}
	return real_open64(path, flags, mode);
}
