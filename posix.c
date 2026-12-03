#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE

#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

size_t page_size(void)
{
	return 0;
}
bool reserved_pages(size_t bytes, PlatformPages* out, Error* err)
{
	return false;
}
bool commit_pages(PlatformPages* pages, size_t bytes, Error* err)
{
	return false;
}
void release_pages(PlatformPages* pages)
{
}

bool platform_path(PathView path, char* buffer, size_t capacity, Error* err)
{
	return false;
}
bool path_join(PathView directory, PathView leaf, CharBuffer dest, PathView* result, Error* err)
{
	return false;
}
bool open_file(PathView path, PlatformFile* out, Error* err)
{
	return false;
}
bool create_file(PathView path, PlatformFile* out, Error* err)
{
	return false;
}
bool read_file(PlatformFile* file, void* buffer, size_t capacity, size_t* bytes_read, Error* err)
{
	return false;
}
bool write_file(PlatformFile* file, const void* data, size_t bytes, Error* err)
{
	return false;
}
bool close_file(PlatformFile* file, Error* err)
{
	return false;
}
void delete_file(PathView path, Error* err)
{
}
bool create_directory(PathView path, Error* err)
{
	return false;
}
bool get_file_time(PlatformFile* file, FileTimeStamp* out, Error* err)
{
	return false;
}
bool file_time(PathView path, FileTimeStamp* out, Error* err)
{
	return false;
}

bool run_process(String command_line, int* exit_code, Error* err)
{
	return false;
}
void sleep_ms(uint32_t milliseconds)
{
}

void load_env(void)
{
}
bool load_library(const char* name, PlatformLibrary* out, Error* err)
{
	return false;
}
