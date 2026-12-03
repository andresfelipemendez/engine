#ifndef ENGINE_API_H
#define ENGINE_API_H
#include<stdint.h>
enum { STORAGE_I32 = 1, STORAGE_U32 = 2 };

typedef struct {
	const char* name;
	uint32_t kind;
	uint64_t offset, size, alignment;
} FieldLayout;

typedef struct {
	const char* name;
	uint32_t field_count;
	uint64_t offset, size, alignment;
	const FieldLayout* fields;
} RegionLayout;

typedef struct {
	uint64_t block_size, block_alignment;
	uint32_t region_count;
	const RegionLayout* regions;
} EngineLayout;

#endif // !ENGINE_API_H
