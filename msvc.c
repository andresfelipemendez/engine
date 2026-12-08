#include "engine_string.h"
#include "platform.h"

#include "error.h"
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <winerror.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

bool load_library(const char* name, PlatformLibrary* library, Error* err)
{
	if (!name || !library) {
		SET_ERROR(err, "load_library: NULL argument");
		return false;
	}

	snprintf(library->name, sizeof(library->name), "%s", name);
	library->kind = KIND_WINDOWS;

	HMODULE h = LoadLibraryA(name);
	if (h == NULL) {
		snprintf(err->message, sizeof(err->message),
			"LoadLibraryA(\"%s\") failed, err = %lu", name, GetLastError());
		return false;
	}

	library->native.win_module = h;
	return true;
}

bool get_file_time(PlatformFile* file, FileTimeStamp* out, Error* err)
{
	if (file->kind != KIND_WINDOWS) {
		snprintf(err->message, sizeof(err->message),
			"get_file_time: not a Windows handle");
		return false;
	}

	FILETIME ft;
	if (!GetFileTime(file->native.win_handle, NULL, NULL, &ft)) {
		snprintf(err->message, sizeof(err->message),
			"GetFileTime failed, err=%lu", GetLastError());
		return false;
	}
	*out = ((FileTimeStamp)ft.dwHighDateTime << 32) |
		   (FileTimeStamp)ft.dwLowDateTime;
	return true;
}

typedef struct WideBuffer {
	wchar_t* data;
	size_t capacity;
} WideBuffer;

#define WIDE_BUFFER(a) ((WideBuffer){ .data = (a), .capacity = ARRAY_COUNT(a) })

static bool native_path(PathView path, WideBuffer dest, Error* err)
{
	if (path.length == 0 || path.length > INT_MAX || dest.capacity < 2 ||
		(dest.capacity - 1) > INT_MAX) {
		SET_ERROR(err, "native_path: invalid path length of buffer capacity");
		return false;
	}
	if (memchr(path.data, '\0', path.length) != NULL) {
		SET_ERROR(err, "native_path: embedded NUL");
		return false;
	}
	int slots = (int)(dest.capacity - 1);
	int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data,
		(int)path.length, dest.data, slots);
	if (written == 0) {
		SET_ERROR(err, "native_path: UTF-8 conversion failed, err=%lu",
			GetLastError());
		return false;
	}
	dest.data[written] = L'\0';
	return true;
}

bool open_file(PathView path, PlatformFile* out, Error* err)
{
	wchar_t native[MAX_PATH];
	if (!native_path(path, WIDE_BUFFER(native), err)) {
		return false;
	}

	HANDLE h = CreateFileW(native, GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
		OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

	if (h == INVALID_HANDLE_VALUE) {
		SET_ERROR(err, "open_file: CreateFileW(\"%.*s\") failed, err=%lu",
			(int)path.length, path.data, GetLastError());
		return false;
	}
	out->kind = KIND_WINDOWS;
	out->native.win_handle = h;
	return true;
}

bool create_file(PathView path, PlatformFile* out, Error* err)
{
	wchar_t native[MAX_PATH];
	if (!native_path(path, WIDE_BUFFER(native), err)) {
		return false;
	}

	HANDLE h = CreateFileW(native, GENERIC_WRITE,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
		CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE) {
		SET_ERROR(err, "create_file: CreateFileW(\"%.*s\") failed, err=%lu",
			(int)path.length, path.data, GetLastError());
		return false;
	}
	out->kind = KIND_WINDOWS;
	out->native.win_handle = h;
	return true;
}

bool read_file(
	PlatformFile* file, ByteBuffer dest, ByteView* result, Error* err)
{
	if (dest.capacity == 0) {
		SET_ERROR(err, "read_file: empty destination");
		return false;
	}
	DWORD request = dest.capacity > MAXWORD ? MAXWORD : (DWORD)dest.capacity;
	DWORD got = 0;
	if (!ReadFile(file->native.win_handle, dest.data, request, &got, NULL)) {
		SET_ERROR(err, "read_file: ReadFile failed, err=%lu", GetLastError());
		return false;
	}
	*result = (ByteView){ .data = dest.data, .length = (size_t)got };
	return true;
}

bool close_file(PlatformFile* file, Error* err)
{
	if (!CloseHandle(file->native.win_handle)) {
		SET_ERROR(
			err, "close_file: CloseHandle failed, err=%lu", GetLastError());
		return false;
	}

	return true;
}

size_t page_size(void)
{
	SYSTEM_INFO info;
	GetSystemInfo(&info);
	return (size_t)info.dwPageSize;
}

static bool copy_native_text(String text, CharBuffer dest, Error* err)
{
	if (text.length >= dest.capacity) {
		SET_ERROR(err,
			"native text: %zu payload bytes exceed capacity %zu with "
			"terminator",
			text.length, dest.capacity);
		return false;
	}
	if (text.length != 0) {
		if (memchr(text.data, '\0', text.length) != NULL) {
			SET_ERROR(err, "native text: embedded NUL");
			return false;
		}
		memcpy(dest.data, text.data, text.length);
	}
	dest.data[text.length] = '\0';
	return true;
}

bool platform_path(PathView path, CharBuffer buffer, Error* err)
{
	if (path.length == 0) {
		SET_ERROR(err, "platform_path: empty path");
		return false;
	}
	return copy_native_text(
		(String){ .data = path.data, .length = path.length }, buffer, err);
}

bool path_join(PathView directory, PathView leaf, CharBuffer dest,
	PathView* result, Error* err)
{
	if (directory.length == 0 || leaf.length == 0 ||
		memchr(directory.data, '\0', directory.length) != NULL ||
		memchr(leaf.data, '\0', leaf.length) != NULL ||
		memchr(leaf.data, '/', leaf.length) != NULL ||
		memchr(leaf.data, '\\', leaf.length) != NULL ||
		memchr(leaf.data, ':', leaf.length) != NULL) {
		return false;
	}

	if (directory.length >= dest.capacity) {
		SET_ERROR(err, "path_join: no room for directory and terminator");
		return false;
	}

	size_t slash = directory.data[directory.length - 1] == '/' ? 0 : 1;
	size_t remaining = dest.capacity - 1 - directory.length;
	if (slash > remaining || leaf.length > remaining - slash) {
		SET_ERROR(err, "path_join: no room for separator and filename");
		return false;
	}

	memcpy(dest.data, directory.data, directory.length);
	size_t used = directory.length;
	if (slash != 0) {
		dest.data[used] = '/';
		used++;
	}
	memcpy(dest.data + used, leaf.data, leaf.length);
	used += leaf.length;
	dest.data[used] = '\0';
	*result = (PathView){ .data = dest.data, .length = used };
	return true;
}

bool reserve_pages(size_t bytes, PlatformPages* out, Error* err)
{
	size_t page = page_size();
	size_t rounded = ((bytes + (page - 1)) / page) * page;
	void* base = VirtualAlloc(NULL, rounded, MEM_RESERVE, PAGE_NOACCESS);
	if (base == NULL) {
		SET_ERROR(err, "reserve_pages");
		return false;
	}
	out->base = base;
	out->reserved = rounded;
	out->commited = 0;
	return true;
}

bool commit_pages(PlatformPages* pages, size_t bytes, Error* err)
{
	if (bytes > pages->reserved) {
		SET_ERROR(err, "commit_pages: %zu bytes is past %zu reserved", bytes,
			pages->reserved);
		return false;
	}
	size_t page = page_size();
	size_t rounded = ((bytes + (page - 1)) / page) * page;
	if (rounded <= pages->commited) {
		return true;
	}
	if (VirtualAlloc(pages->base, rounded, MEM_COMMIT, PAGE_READWRITE) ==
		NULL) {
		SET_ERROR(err,
			"commit_pages: VirtualAlloc of %zu bytes failed, err=%lu", bytes,
			GetLastError());
		return false;
	}
	pages->commited = rounded;
	return true;
}

void release_pages(PlatformPages* pages)
{
	VirtualFree(pages->base, 0, MEM_RELEASE);
	PlatformPages empty = { 0 };
	*pages = empty;
}

bool create_directory(PathView path, Error* err)
{
	wchar_t native[MAX_PATH];
	if (!native_path(path, WIDE_BUFFER(native), err)) {
		return false;
	}

	if (!CreateDirectoryW(native, NULL) &&
		GetLastError() != ERROR_ALREADY_EXISTS) {
		SET_ERROR(err,
			"create_directory: CreateDirectoryW(\"%.*s\") failed, err =%lu",
			(int)path.length, path.data, GetLastError());
		return false;
	}
	return true;
}

bool write_file(PlatformFile* file, ByteView source, Error* err)
{
	if (source.length == 0) {
		return true;
	}
	if (source.length > MAXWORD) {
		SET_ERROR(err, "write_file: %zu bytes does not fir one WriteFile call",
			source.length);
		return false;
	}

	DWORD written = 0;
	if (!WriteFile(file->native.win_handle, source.data, (DWORD)source.length,
			&written, NULL)) {
		SET_ERROR(err, "write_file: WriteFile failed, err=%lu", GetLastError());
		return false;
	}
	if (written != source.length) {
		SET_ERROR(
			err, "write_file: wrote %lu of %zu bytes", written, source.length);
		return false;
	}
	return true;
}

void load_env()
{
	// Hardcoded from: vcvars64.bat && set  (VS 18.9.3, MSVC 14.51.36231,
	// WinSDK 10.0.26100.0)
	_putenv(
		"INCLUDE=C:\\Program Files\\Microsoft Visual "
		"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51.36231\\include;C:"
		"\\Program Files\\Microsoft Visual "
		"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51.36231\\ATLMFC\\include;"
		"C:\\Program Files\\Microsoft Visual "
		"Studio\\18\\Community\\VC\\Auxiliary\\VS\\include;C:\\Program Files "
		"(x86)\\Windows Kits\\10\\include\\10.0.26100.0\\ucrt;C:\\Program "
		"Files (x86)\\Windows Kits\\10\\include\\10.0.26100.0\\um;C:\\Program "
		"Files (x86)\\Windows "
		"Kits\\10\\include\\10.0.26100.0\\shared;C:\\Program Files "
		"(x86)\\Windows Kits\\10\\include\\10.0.26100.0\\winrt;C:\\Program "
		"Files (x86)\\Windows "
		"Kits\\10\\include\\10.0.26100.0\\cppwinrt;C:\\Program Files "
		"(x86)\\Windows Kits\\NETFXSDK\\4.8\\include\\um");
	_putenv("LIB=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51."
			"36231\\ATLMFC\\lib\\x64;C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51.36231\\lib\\x64;C:"
			"\\Program Files (x86)\\Windows "
			"Kits\\NETFXSDK\\4.8\\lib\\um\\x64;C:\\Program Files "
			"(x86)\\Windows Kits\\10\\lib\\10.0.26100.0\\ucrt\\x64;C:\\Program "
			"Files (x86)\\Windows Kits\\10\\lib\\10.0.26100.0\\um\\x64");
	_putenv("LIBPATH=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51."
			"36231\\ATLMFC\\lib\\x64;C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51.36231\\lib\\x64;C:"
			"\\Program Files (x86)\\Windows "
			"Kits\\10\\UnionMetadata\\10.0.26100.0;C:\\Program Files "
			"(x86)\\Windows Kits\\10\\References\\10.0.26100.0");
	_putenv(
		"PATH=C:\\Program Files\\Microsoft Visual "
		"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51."
		"36231\\bin\\HostX64\\x64;C:\\Program Files (x86)\\Windows "
		"Kits\\10\\bin\\10.0.26100.0\\x64;C:\\WINDOWS\\system32;C:\\WINDOWS");
	_putenv("WindowsSdkDir=C:\\Program Files (x86)\\Windows Kits\\10\\");
	_putenv("WindowsSDKVersion=10.0.26100.0\\");
	_putenv("WindowsSDKLibVersion=10.0.26100.0\\");
	_putenv(
		"NETFXSDKDir=C:\\Program Files (x86)\\Windows Kits\\NETFXSDK\\4.8\\");
	_putenv("UCRTVersion=10.0.26100.0");
	_putenv("VCToolsInstallDir=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\Tools\\MSVC\\14.51.36231\\");
	_putenv("VCToolsVersion=14.51.36231");
	_putenv("VisualStudioVersion=18.0");
	_putenv("Platform=x64");
	_putenv("FrameworkDir=C:\\Windows\\Microsoft.NET\\Framework64\\");
	_putenv("FrameworkDir64=C:\\Windows\\Microsoft.NET\\Framework64\\");
	_putenv("FrameworkVersion=v4.0.30319");
	_putenv("FrameworkVersion64=v4.0.30319");
	_putenv("CommonProgramW6432=C:\\Program Files\\Common Files");
	_putenv("CommonProgramFiles(x86)=C:\\Program Files (x86)\\Common Files");
	_putenv("VSINSTALLDIR=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\");
	_putenv("VCINSTALLDIR=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\");
	_putenv("VSCMD_ARG_app_plat=Desktop");
	_putenv("VSCMD_ARG_HOST_ARCH=x64");
	_putenv("VSCMD_ARG_TGT_ARCH=x64");
	_putenv("VSCMD_VER=18.9.3");
	_putenv(
		"WindowsSdkBinPath=C:\\Program Files (x86)\\Windows Kits\\10\\bin\\");
	_putenv("WindowsSdkVerBinPath=C:\\Program Files (x86)\\Windows "
			"Kits\\10\\bin\\10.0.26100.0\\");
	_putenv("WindowsSDK_ExecutablePath_x64=C:\\Program Files (x86)\\Microsoft "
			"SDKs\\Windows\\v10.0A\\bin\\NETFX 4.8 Tools\\x64\\");
	_putenv("WindowsSDK_ExecutablePath_x86=C:\\Program Files (x86)\\Microsoft "
			"SDKs\\Windows\\v10.0A\\bin\\NETFX 4.8 Tools\\");
	_putenv("WindowsLibPath=C:\\Program Files (x86)\\Windows "
			"Kits\\10\\UnionMetadata\\10.0.26100.0;C:\\Program Files "
			"(x86)\\Windows Kits\\10\\References\\10.0.26100.0");
	_putenv("ExtensionSdkDir=C:\\Program Files (x86)\\Microsoft SDKs\\Windows "
			"Kits\\10\\ExtensionSDKs");
	_putenv("VCToolsRedistDir=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\VC\\Redist\\MSVC\\14.51.36231\\");
	_putenv("VS180COMNTOOLS=C:\\Program Files\\Microsoft Visual "
			"Studio\\18\\Community\\Common7\\Tools\\");
	_putenv("use_x64_llvm=true");
}

void ErrorExit()
{
	// Retrieve the system error message for the last-error code

	LPVOID lpMsgBuf;
	DWORD dw = GetLastError();

	if (FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER |
						  FORMAT_MESSAGE_FROM_SYSTEM |
						  FORMAT_MESSAGE_IGNORE_INSERTS,
			NULL, dw, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
			(LPTSTR)&lpMsgBuf, 0, NULL) == 0) {
		printf("FormatMessage failed");

		ExitProcess(dw);
	}
	printf("error %s\n", (LPCTSTR)lpMsgBuf);

	LocalFree(lpMsgBuf);
	ExitProcess(dw);
}
