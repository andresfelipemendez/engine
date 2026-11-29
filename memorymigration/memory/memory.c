#include "memory.h"
#include <string.h>

bool memory_init(MemoryBlock block) {
	if (!block.base || block.capacity < sizeof(Memory))
		return false;

	size_t cursor = sizeof(Memory);
	const size_t stride = sizeof(Marker);
	const size_t remainder = cursor % stride;
	size_t padding = 0;
	if (remainder != 0) {
		padding = stride - remainder;
	}

	const size_t remaining = block.capacity - cursor;
	if (padding > remaining) {
		return false;
	}

	const size_t usable = remaining - padding;
	if (usable < stride) {
		return false;
	}

	const size_t markers_that_fit = usable / stride;
	if (markers_that_fit < REGION_COUNT)
	{
		return false;
	}

	cursor += padding;

	Memory* index = (Memory*)block.base;
	unsigned char* bytes = block.base;

	*index = (Memory){0};
	for (size_t i = 0; i < REGION_COUNT; ++i) {
		index->regions[i] = (Region){
			.offset = cursor,
			.size = stride
		};
		const int marker_number = (int)i + 1;
		*(Marker*)(bytes + cursor) = (Marker){
			.value = 10 * marker_number
		};
		cursor += stride;
	}
	
	index->front = cursor;
	index->back = block.capacity;
	return true;
}

bool copy_field(const MemoryBlock* src, const MemoryBlock* dest, CopyOp op) {
	if (op.src_offset > src->capacity || op.size > src->capacity - op.src_offset ||
		op.dest_offset > dest->capacity || op.size > dest->capacity - op.dest_offset)
		return false;

	memcpy(dest->base + op.dest_offset, src->base + op.src_offset, op.size);
	return true;
}

static bool fits(int64_t offset, uint64_t size, uint64_t limit)
{
	return offset <= limit && size <= limit - offset;
}

static bool valid_layout(const EngineLayout* layout)
{
	if (layout->block_size > SIZE_MAX || (layout->region_count && !layout->regions)) {
		return false;
	}
	for (uint32_t i = 0; i < layout->region_count; ++i) {
		const RegionLayout* r = &layout->regions[i];
		if (!r->name || !fits(r->offset, r->size, layout->block_size) || (r->field_count && !r->fields)) {
			return false;
		}
		for (uint32_t k = 0; k < i; ++k) {
			if (strcmp(r->name, layout->regions[k].name) == 0) {
				return false;
			}
		}
		for (uint32_t j = 0; j < r->field_count; ++j) {
			const FieldLayout* f = &r->fields[j];
			if (!f->name || (f->kind != STORAGE_I32 && f->kind != STORAGE_U32) ||
				f->size != sizeof(int32_t) || !fits(f->offset, f->size, r->size)) {
				return false;
			}
			for (uint32_t k = 0; k < j; ++k) {
				if (strcmp(f->name, r->fields[k].name) == 0) {
					return false;
				}
			}
		}
	}
	return true;
}

bool build_copy_plan(const EngineLayout* src, const EngineLayout* dest, CopyOp* ops, size_t limit, size_t* count)
{
	size_t n = 0;
	*count = 0;

	if (!valid_layout(src) || !valid_layout(dest)) {
		return false;
	}

	for (uint32_t i = 0; i < src->region_count; ++i) {
		const RegionLayout* a = &src->regions[i];
		for (uint32_t j = 0; j < dest->region_count; ++j) {
			const RegionLayout* b = &dest->regions[j];
			if (strcmp(a->name, b->name) != 0) {
				continue;
			}
			for (uint32_t x = 0; x < a->field_count; ++x) {
				const FieldLayout* from = &a->fields[x];
				for (uint32_t y = 0; y < b->field_count; ++y) {
					const FieldLayout* to = &b->fields[y];
					if (strcmp(from->name, to->name) != 0) {
						continue;
					}
					if (from->kind != to->kind || from->size != to->size || n == limit) {
						return false;
					}
					ops[n++] = (CopyOp){
						.src_offset = (size_t)(a->offset + from->offset),
						.dest_offset = (size_t)(b->offset + to->offset),
						.size = (size_t)from->size
					};
				}
			}
		}
	}
	*count = n;
	return true;
}

bool describe_game(MemoryBlock block, const FieldLayout* fields, uint32_t count, RegionLayout* region, EngineLayout* layout)
{
	if (!block.base || block.capacity < sizeof(Memory)) {
		return false;
	}
	const Memory* index = (const Memory*)block.base;
	const Region* game = &index->regions[REGION_GAME];
	if (game->offset < sizeof(Memory) || !fits(game->offset, game->size, block.capacity)) {
		return false;
	}

	*region = (RegionLayout){
		.name = "Game",
		.field_count = count,
		.offset = game->offset,
		.size = game->size,
		.alignment = sizeof(int32_t),
		.fields = fields,
	};
	*layout = (EngineLayout){
		.block_size = block.capacity,
		.block_alignment = 1,
		.region_count = 1,
		.regions = region,
	};

	return true;
}
