#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdbool.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define POLL_MS 250

static bool is_source(const char* name)
{
	size_t length = strlen(name);
	return length > 2 && (strcmp(name + length - 2, ".c") == 0 || strcmp(name + length - 2, ".h") == 0);
}

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define COMPILE_BUILDER "cl /nologo /std:c11 /W4 /Zi build.c /Fe:.\\build.exe /Fo:out\\ /Fd:out\\"
#define RUN_BUILDER ".\\build.exe"

#define ENV_FILE "out\\vcvars.env"
#define VCVARS "C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\VC\\Auxiliary\\Build\\vcvars64.bat"

#define DUMP_VCVARS                                                                                         \
	"cmd /v:on /c \"set INCLUDE=& set LIB=& set LIBPATH=& set \"PATH=%SystemRoot%\\System32;%SystemRoot%\"" \
	"& call \"" VCVARS "\" >nul 2>nul && (echo !PATH!;& echo !INCLUDE!& echo !LIB!) > " ENV_FILE "\""

static bool found(const char* file, const char* variable)
{
	char path[MAX_PATH] = "";
	return _searchenv_s(file, variable, path, sizeof(path)) == 0 && path[0] != '\0';
}

static bool compiler_works(void)
{
	return found("cl.exe", "PATH") &&
		   found("link.exe", "PATH") &&
		   found("vcruntime.h", "INCLUDE") &&
		   found("stdio.h", "INCLUDE") &&
		   found("windows.h", "INCLUDE") &&
		   found("vcruntime.lib", "LIB") &&
		   found("ucrt.lib", "LIB") &&
		   found("kernel32.lib", "LIB");
}

static bool apply_env_file(void)
{
	char path[_MAX_ENV];
	char include[_MAX_ENV];
	char lib[_MAX_ENV];
	FILE* file = fopen(ENV_FILE, "r");
	if (file == NULL) {
		return false;
	}

	fgets(path, sizeof(path), file);
	fgets(include, sizeof(path), file);
	fgets(lib, sizeof(path), file);
	fclose(file);

	include[strcspn(include, "\r\n")] = '\0';
	lib[strcspn(lib, "\r\n")] = '\0';

	const char* old = getenv("PATH");
	if (old == NULL) {
		old = "";
	}
	size_t length = strcspn(path, "\r\n");
	if (length + strlen(old) >= _MAX_ENV) {
		printf("devenv: PATH would be longer than Windows allows\n");
		return false;
	}
	strcpy(path + length, old);

	return _putenv_s("PATH", path) == 0 &&
		   _putenv_s("INCLUDE", include) == 0 &&
		   _putenv_s("LIB", lib) == 0;
}

static bool load_env(void)
{
	if (compiler_works()) {
		return true;
	}
	if (apply_env_file() && compiler_works()) {
		return true;
	}
	printf("devenv: saved compiler paths don't work, running vcvars64.bat once\n");
	fflush(stdout);
	CreateDirectoryA("out", NULL);
	return system(DUMP_VCVARS) == 0 && apply_env_file() && compiler_works();
}

static void sleep_ms(unsigned millisenconds)
{
	Sleep(millisenconds);
}

void make_out_directory(void)
{
	CreateDirectoryA("out", NULL);
}

static uint64_t directory_stamp(const char* directory)
{
	char pattern[MAX_PATH];
	uint64_t sum = 0;
	WIN32_FIND_DATAA entry;
	snprintf(pattern, sizeof(pattern), "%s\\*", directory);
	HANDLE search = FindFirstFileA(pattern, &entry);
	if (search == INVALID_HANDLE_VALUE) {
		return 0;
	}
	do {
		if (is_source(entry.cFileName)) {
			sum += ((uint64_t)entry.ftLastWriteTime.dwHighDateTime << 32) |
				   entry.ftLastWriteTime.dwLowDateTime;
		}
	} while (FindNextFileA(search, &entry));
	FindClose(search);
	return sum;
}
#else

#endif

static const char* const directories[] = {
	".",
	"memory",
	"memory_test"
};

static uint64_t source_stamp(void)
{
	uint64_t sum = 0;
	for (size_t i = 0; i < sizeof(directories) / sizeof(directories[0]); ++i) {
		sum += directory_stamp(directories[i]);
	}
	return sum;
}

static void build_and_test(void)
{
	fflush(stdout);
	if (system(COMPILE_BUILDER) == 0 && system(RUN_BUILDER) == 0) {
		printf("=== PASS ===\n");
	} else {
		printf("=== FAIL ===\n");
	}
	fflush(stdout);
}

int main(void)
{
	make_out_directory();
	if (!load_env()) {
		printf("devenv: no compiler\n");
		return 1;
	}
	uint64_t built = 0;
	uint64_t previous = 0;
	for (;;) {
		uint64_t current = source_stamp();
		if (current != built && current == previous) {
			built = current;
			build_and_test();
		}
		previous = current;
		sleep_ms(POLL_MS);
	}
}
