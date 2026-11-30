#include "pch.h"
#include "memory.h"
#include "generate_memory.h"

static void CheckCursors(MemoryBlock block) 
{
	ASSERT_TRUE(memory_init(block));
	const Memory* index = (const Memory*)block.base;

	const Region* engine = &index->regions[REGION_ENGINE];
	const Region* game = &index->regions[REGION_GAME];
	const Region* editor = &index->regions[REGION_EDITOR];

	ASSERT_EQ(sizeof(Marker), engine->size);
	ASSERT_EQ(sizeof(Marker), engine->size);

	const size_t after_engine = engine->offset + engine->size;
	const size_t after_game = game->offset + game->size;
	const size_t after_editor = editor->offset + editor->size;

	EXPECT_EQ(after_engine, game->offset);
	EXPECT_EQ(after_game, editor->offset);
	EXPECT_EQ(after_editor, index->front);

	EXPECT_EQ(block.capacity, index->back);
}

TEST(MemoryInit, SetsCurors) 
{
	const size_t capacity = 256;
	MemoryBlock block = {(unsigned char*)malloc(capacity), capacity};
	ASSERT_TRUE(block.base != NULL);
	CheckCursors(block);
	free(block.base);
}

TEST(MemoryInit, RejectsUndesizeBlock)
{
	Memory storage = { 0 };
	MemoryBlock block = { (unsigned char*)&storage,sizeof(storage) - 1 };
	EXPECT_FALSE(memory_init(block));
}

TEST(MemoryInit, RejectsNullBlock)
{
	MemoryBlock block = { NULL, 256 };
	EXPECT_FALSE(memory_init(block));
}

typedef struct { int hp; } PlayerV1;
typedef struct {
	int ammo; 
	int hp;
} PlayerV2;

TEST(ScalarMigration, CopierHpAndKeepsAmmoDefault) {
	const PlayerV1 prev = { 37 };
	PlayerV2 next = { 0 };
	next.ammo = 12;
	const CopyOp copy_hp = {
		offsetof(PlayerV1, hp), offsetof(PlayerV2,hp), sizeof(prev.hp)
	};

	const MemoryBlock src = { (unsigned char*)&prev,sizeof(prev) };
	const MemoryBlock dest = { (unsigned char*)&next,sizeof(next) };

	ASSERT_TRUE(copy_field(&src, &dest, copy_hp));
	EXPECT_EQ(37,prev.hp);
	EXPECT_EQ(37, next.hp);
	EXPECT_EQ(12, next.ammo);
}


TEST(ScalarMigration, RejectsCopyPastDestination) {
	const PlayerV1 prev = { 37 };
	PlayerV2 next[2] = {0};
	next[0].ammo = 12;
	next[1].hp = -1;

	const MemoryBlock src = { (unsigned char*)&prev,sizeof(prev) };
	const MemoryBlock dest = { (unsigned char*)&next,sizeof(next[0])};

	const CopyOp copy_hp = {
		offsetof(PlayerV1, hp), dest.capacity, sizeof(prev.hp)
	};

	ASSERT_FALSE(copy_field(&src, &dest, copy_hp));
	EXPECT_EQ(0, next[0].hp);
	EXPECT_EQ(12, next[0].ammo);
	EXPECT_EQ(-1, next[1].hp);
}

typedef struct { int32_t hp; } PlanPlayerV1;
typedef struct { int32_t ammo, hp; } PlanPlayerV2;

static const FieldLayout old_hp = {
	.name = "hp",
	.kind = STORAGE_I32,
	.offset = offsetof(PlanPlayerV1, hp),
	.size = sizeof(int32_t),
	.alignment = alignof(int32_t)
};

static const FieldLayout new_fields[] = {
	{
		.name = "ammo",
		.kind = STORAGE_I32,
		.offset = offsetof(PlanPlayerV2, ammo),
		.size = sizeof(int32_t),
		.alignment = alignof(int32_t)
	},
	{
		.name = "hp",
		.kind = STORAGE_I32,
		.offset = offsetof(PlanPlayerV2, hp),
		.size = sizeof(int32_t),
		.alignment = alignof(int32_t)
	},
};

static bool PlanPlayer(const FieldLayout* fields, uint32_t field_count, CopyOp* op, size_t* count)
{
	const RegionLayout old_region = {
		.name = "Player",
		.field_count = 1,
		.offset = 0,
		.size = sizeof(PlanPlayerV1),
		.alignment = alignof(PlanPlayerV1),
		.fields = &old_hp,
	};
	const RegionLayout new_region = {
		.name = "Player",
		.field_count = field_count,
		.offset = 0,
		.size = sizeof(PlanPlayerV2),
		.alignment = alignof(PlanPlayerV2),
		.fields = fields,
	};
	const EngineLayout old_layout = {
		.block_size = sizeof(PlanPlayerV1),
		.block_alignment = alignof(PlanPlayerV1),
		.region_count = 1,
		.regions = &old_region,
	};
	const EngineLayout new_layout = {
		.block_size = sizeof(PlayerV2),
		.block_alignment = alignof(PlanPlayerV2),
		.region_count = 1,
		.regions = &new_region,
	};
	return build_copy_plan(&old_layout, &new_layout, op, 1, count);
}

TEST(CopyPlan, MovesOnlyHp)
{
	CopyOp op = { 0 };
	size_t count = 0;
	ASSERT_TRUE(PlanPlayer(new_fields, 2, &op, &count));
	ASSERT_EQ(1u, count);
	EXPECT_EQ(offsetof(PlanPlayerV1, hp), op.src_offset);
	EXPECT_EQ(offsetof(PlanPlayerV2, hp), op.dest_offset);
	EXPECT_EQ(sizeof(int32_t), op.size);

	PlanPlayerV1 src_player = { .hp = 37 };
	PlanPlayerV2 dest_player = { .ammo = 12, .hp = 0 };
	const MemoryBlock source = {
		.base = (unsigned char*)&src_player,
		.capacity = sizeof(src_player),
	};
	const MemoryBlock dest = {
		.base = (unsigned char*)&dest_player,
		.capacity = sizeof(dest_player),
	};
	ASSERT_TRUE(copy_field(&source, &dest, op));
	EXPECT_EQ(37, dest_player.hp);
	EXPECT_EQ(12, dest_player.ammo);
}

static void CheckGameSlot(MemoryBlock block)
{
	ASSERT_TRUE(memory_init(block));

	const Memory* index = (const Memory*)block.base;
	const Region* game = &index->regions[REGION_GAME];
	ASSERT_GE(game->offset, sizeof(Memory));
	ASSERT_LE(game->offset, block.capacity);
	ASSERT_EQ(0u, game->offset % sizeof(Marker));
	ASSERT_EQ(sizeof(Marker), game->size);
	ASSERT_LE(game->size, block.capacity - game->offset);

	const unsigned char* bytes = block.base;
	const Marker* marker = (const Marker*)(bytes + game->offset);
	EXPECT_EQ(20, marker->value);
}

TEST(MemoryIndex, FindsGameInFixedSlot)
{
	const size_t capacity = 256;
	MemoryBlock block = {
		.base=(unsigned char*)malloc(capacity),
		.capacity = capacity,
	};

	ASSERT_TRUE(block.base != NULL);
	CheckGameSlot(block);
	free(block.base);
}

typedef struct { 
	int32_t hp;  
} LiveGame;

typedef struct {
	Memory index;
	int32_t engine[1];
	LiveGame game;
} LiveV1;

TEST(LiveLayout, DescribesOneGame)
{
	LiveV1 fixture = { 0 };
	fixture.index.regions[REGION_GAME].offset = offsetof(LiveV1, game);
	fixture.index.regions[REGION_GAME].size = sizeof(LiveGame);
	MemoryBlock block = {
		.base = (unsigned char*)&fixture,
		.capacity = sizeof(fixture)
	};
	const FieldLayout hp = {
		.name = "hp",
		.kind = STORAGE_I32,
		.offset = offsetof(LiveGame, hp),
		.size = sizeof(int32_t),
		.alignment = alignof(int32_t),
	};
	RegionLayout region = { 0 };
	EngineLayout layout = { 0 };
	ASSERT_TRUE(describe_game(block, &hp, 1, &region, &layout));
	ASSERT_EQ(1u, layout.region_count);
	ASSERT_EQ(&region, layout.regions);
	EXPECT_EQ(offsetof(LiveV1, game), region.offset);
	EXPECT_EQ(&hp, region.fields);
}

typedef struct {
	Memory index;
	int32_t engine[2];
	LiveGame game;
} LiveV2;

TEST(LiveLayout, FindsHpAfterGameMoves)
{
	LiveV1 source_block = { 0 };
	LiveV2 destination_block = { 0 };
	source_block.game.hp = 37;
	destination_block.engine[1] = 99;
	source_block.index.regions[REGION_GAME].offset = offsetof(LiveV1, game);
	source_block.index.regions[REGION_GAME].size = sizeof(LiveGame);
	destination_block.index.regions[REGION_GAME].offset= offsetof(LiveV2, game);
	destination_block.index.regions[REGION_GAME].size = sizeof(LiveGame);
	const MemoryBlock source = {
		.base=(unsigned char*)&source_block,
		.capacity=sizeof(source_block),
	};
	const MemoryBlock destination = {
		.base = (unsigned char*)&destination_block,
		.capacity = sizeof(destination_block),
	};
	const FieldLayout hp = {
		.name = "hp",
		.kind = STORAGE_I32,
		.offset = offsetof(LiveGame,hp),
		.size = sizeof(int32_t),
		.alignment = alignof(int32_t),
	};
	RegionLayout source_region = { 0 }, destination_region = { 0 };
	EngineLayout source_layout = { 0 }, destination_layout = { 0 };
	ASSERT_TRUE(describe_game(source, &hp, 1, &source_region, &source_layout));
	ASSERT_TRUE(describe_game(destination, &hp, 1, &destination_region, &destination_layout));
	ASSERT_NE(source_region.offset, destination_region.offset);

	CopyOp op = { 0 };
	size_t count = 0;
	ASSERT_TRUE(build_copy_plan(&source_layout, &destination_layout, &op, 1, &count));
	ASSERT_EQ(1u, count);
	const uint64_t expected_source_offset = source_region.offset + hp.offset;
	const uint64_t expected_destination_offset = destination_region.offset + hp.offset;
	ASSERT_EQ(expected_source_offset, op.src_offset);
	ASSERT_EQ(expected_destination_offset, op.dest_offset);
	ASSERT_TRUE(copy_field(&source,&destination,op));
	ASSERT_EQ(37, destination_block.game.hp);
	ASSERT_EQ(99, destination_block.engine[1]);
}

TEST(SchemaParser, ParsesOneField) {
	const char text[] = "struct Player { i32 hp}";
	EXPECT_EQ(1, schema_field_count(text, sizeof(text) - 1));
}


TEST(SchemaParser, ParsesTwoField) {
	const char text[] = "struct Player { i32 hp i32 hp}";
	EXPECT_EQ(2, schema_field_count(text, sizeof(text) - 1));
}