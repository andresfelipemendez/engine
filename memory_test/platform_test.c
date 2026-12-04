#include "utest.h"
#include "../platform.h"

#include <stdint.h>
#include <string.h>

UTEST(Pages, PageSizeIsAPowerOfTwo)
{
	size_t page = page_size();
	ASSERT_GE(page, (size_t)4096);
	EXPECT_EQ((size_t)0, page & (page - 1));
}

UTEST(Pages, ReserveReturnsAlignedBaseWithNothingCommited)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };

	size_t page = page_size();

	ASSERT_TRUE_MSG(reserve_pages(page, &pages, &err), err.message);
	EXPECT_TRUE(pages.base != NULL);
	EXPECT_EQ((uintptr_t)0, (uintptr_t)pages.base % page);
	EXPECT_EQ(page, pages.reserved);
	EXPECT_EQ(0, pages.commited);

	release_pages(&pages);
}

UTEST(Pages, ReserveRoundsUpToAWholePage)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t page = page_size();

	ASSERT_TRUE_MSG(reserve_pages(page + 1, &pages, &err), err.message);
	EXPECT_EQ(2 * page, pages.reserved);

	release_pages(&pages);
}

UTEST(Pages, ReleasesZeroesTheStruct)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };

	ASSERT_TRUE_MSG(reserve_pages(page_size(), &pages, &err), err.message);

	release_pages(&pages);

	EXPECT_TRUE(pages.base == NULL);
	EXPECT_EQ((size_t)0, pages.reserved);
	EXPECT_EQ((size_t)0, pages.commited);
}
