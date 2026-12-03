#include "arena.h"
#include <stdarg.h>
#include <stdbool.h>

void arena_init(Arena* arena, void* memory, size_t capacity)
{
	*arena = (Arena){
		.base = memory,
		.capacity = capacity,
		.used = 0
	};
}

void* arena_alloc(Arena* arena, size_t size, size_t alignment)
{
	if (size == 0 || alignment == 0) {
		return NULL;
	}
	// alignment = 8           1 0 0 0
	// alignment - 1 = 7       0 1 1 1
	// AND = 0                 0 0 0 0
	
	// alignment = 6           0 1 1 0
	// alignment - 1 = 5       0 1 0 1
	// ==== AND = 4 ====       0 1 0 0

	const bool is_power_of_two = (alignment & (alignment - 1)) == 0;
	if (!is_power_of_two) {
		return NULL;
	}

	const size_t bytes_remaining = arena->capacity - arena->used;
	unsigned char* cursor = arena->base + arena->used;
	const uintptr_t cursor_address = (uintptr_t)cursor;
	const size_t remainder = cursor_address % alignment;
	size_t padding = 0;
	if (remainder != 0) {
		padding = alignment - remainder;
	}

	if (padding > bytes_remaining) {
		return NULL;
	}

	const size_t bytes_after_padding = bytes_remaining - padding;
	if (size > bytes_after_padding) {
		return NULL;
	}

	signed char* aligned_start = cursor + padding;
	arena->used += padding;
	arena->used += size;
	return aligned_start;
}
