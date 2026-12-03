#include "pch.h"
#include "arena.h"
#include <stdint.h>

TEST(Arena, LendsOneByte) {
	unsigned char bytes[8];
	Arena arena;
	arena_init(&arena, bytes, sizeof(bytes));
	ASSERT_EQ((void*)bytes, arena_alloc(&arena, 1, 1));
	EXPECT_EQ(1u, arena.used);
}


TEST(Arena, OversizedRequestDoesNotConsumeSpace) {
	unsigned char bytes[8];
	Arena arena;
	arena_init(&arena, bytes, sizeof(bytes));
	ASSERT_TRUE(arena_alloc(&arena, 7, 1) != NULL);
	ASSERT_TRUE(arena_alloc(&arena, 2, 1) == NULL);
	EXPECT_EQ(7u, arena.used);
}


TEST(Arena, PadsTheNextSlice)
{
	alignas(8) unsigned char bytes[16];
	Arena arena;
	arena_init(&arena, bytes, sizeof(bytes));
	ASSERT_EQ((void*)bytes, arena_alloc(&arena, 3, 1));
	EXPECT_EQ((void*)(bytes + 8), arena_alloc(&arena, 8, 8));
	EXPECT_EQ(sizeof(bytes), arena.used);
}