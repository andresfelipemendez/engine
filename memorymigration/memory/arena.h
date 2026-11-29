#ifndef ARENA_H
#define ARENA_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	unsigned char* base;
	size_t capacity;
	size_t used;
} Arena;

void arena_init(Arena* arena, void* memory, size_t capacity);
void* arena_alloc(Arena* arena, size_t I, size_t alignment);

#ifdef __cplusplus
}
#endif

#endif /* ARENA_H */
