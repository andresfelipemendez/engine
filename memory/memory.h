#ifndef MEMORY_H
#define MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include "engine_api.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	unsigned char* base;
	size_t capacity;
} MemoryBlock;

typedef struct {
	size_t offset;
	size_t length;
} StringRef;

typedef struct {
	size_t src_offset;
	size_t dest_offset;
	size_t size;
} CopyOp;

typedef enum {
	REGION_ENGINE,
	REGION_GAME,
	REGION_EDITOR,
	REGION_COUNT
} RegionType;

typedef struct {
	size_t offset;
	size_t size;
} Region;

typedef struct {
	size_t back;
	size_t front;
	Region regions[REGION_COUNT];
} Memory;

typedef struct {
	int value;
} Marker;

bool memory_init(MemoryBlock block);
bool copy_field(const MemoryBlock* src, const MemoryBlock* dest, CopyOp op);
bool build_copy_plan(const EngineLayout* src, const EngineLayout* dest, CopyOp* ops, size_t limit, size_t* count);

bool describe_game(MemoryBlock block, const FieldLayout* fields, uint32_t count, RegionLayout* region, EngineLayout* layout);

#ifdef __cplusplus
}
#endif

#endif // !MEMORY_H
