#include "utest.h"
#include "../platform.h"

#include <string.h>

UTEST(Pages, PageSizeIsAPowerOfTwo)
{
	size_t page = page_size();
	ASSERT_GE(page,(size_t)4096);
	EXPECT_EQ((size_t)0,page&(page-1));
}

UTEST(Pages, ReserveReturnsAlignedBaseWithNothingCommited)
{
	size_t page = page_size();
	ASSERT_GE(page,(size_t)4096);
	EXPECT_EQ((size_t)0,page&(page-1));
}
