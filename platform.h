#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "error.h"
#include "engine_string.h"
#include "buffer.h"

typedef struct PathView {
    const char* data;
    size_t length;
} PathView;

#define PATH_VIEW(a) ((PathView){ .data(a), length = sizeof(a) - 1 })

typedef enum PlatformKind {
    KIND_WINDOWS,
    KIND_POSIX
} PlatformKind;


typedef uint64_t FileTimeStamp;

typedef struct PlatformFile {
    PlatformKind kind;
    union {
        void* win_handle;
        int posix_fd;
    } native;
} PlatformFile;

typedef struct PlatformPages {
    unsigned char* base;
    size_t reserved;
    size_t commited;
} PlatformPages;

typedef struct PlatformLibrary {
    PlatformKind kind;
    union {
        void* win_module;
        void* posix_handle;
    } native;
    char name[256];
} PlatformLibrary;

size_t page_size(void);
bool reserved_pages(size_t bytes, PlatformPages* out, Error* err);
bool commit_pages(PlatformPages* pages, size_t bytes, Error* err);
void release_pages(PlatformPages* pages);

bool platform_path(PathView path, char* buffer, size_t capacity, Error* err);
bool path_join(PathView directory, PathView leaf, CharBuffer dest, PathView* result, Error* err);

bool open_file(PathView path, PlatformFile* out, Error* err);
bool create_file(PathView path, PlatformFile* out, Error* err);
bool read_file(PlatformFile* file, void* buffer, size_t capacity, size_t* bytes_read, Error* err);
bool write_file(PlatformFile* file, const void* data, size_t bytes, Error* err);
void close_file(PlatformFile* file, Error* err);
void delete_file(PathView path, Error* err);

bool create_directory(PathView path, Error* err);
bool get_file_time(PlatformFile* file, FileTimeStamp* out, Error* err);
bool file_time(PathView path, FileTimeStamp* out, Error* err);

bool run_process(String command_line, int* exit_code, Error* err);
void sleep_ms(uint32_t milliseconds);

void load_env(void);
bool load_library(const char* name, PlatformLibrary* out, Error* err);

#endif
