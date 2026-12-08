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

UTEST(Pages, CommitMakesBytesWritable)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t page = page_size();
	ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);

	ASSERT_TRUE_MSG(commit_pages(&pages, page, &err), err.message);
	EXPECT_EQ(page, pages.commited);

	pages.base[0] = 0x37;
	pages.base[page - 1] = 0x12;
	EXPECT_EQ(0x37, pages.base[0]);
	EXPECT_EQ(0x12, pages.base[page - 1]);

	release_pages(&pages);
}

UTEST(Pages, CommitRoundsUpToWholePage)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t page = page_size();
	ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);

	ASSERT_TRUE_MSG(commit_pages(&pages, 1, &err), err.message);
	EXPECT_EQ(page, pages.commited);

	release_pages(&pages);
}

UTEST(Pages, CommitAgainKeepsContents)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t page = page_size();
	ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);
	ASSERT_TRUE_MSG(commit_pages(&pages, page, &err), err.message);
	pages.base[0] = 0x37;

	ASSERT_TRUE_MSG(commit_pages(&pages, 2 * page, &err), err.message);
	EXPECT_EQ(2 * page, pages.commited);
	EXPECT_EQ(0x37, pages.base[0]);
	pages.base[page] = 0x12;
	EXPECT_EQ(0x12, pages.base[page]);
	release_pages(&pages);
}

UTEST(Pages, CommitNeverShrinks)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t page = page_size();
	ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);
	ASSERT_TRUE_MSG(commit_pages(&pages, 2 * page, &err), err.message);
	ASSERT_TRUE_MSG(commit_pages(&pages, 1, &err), err.message);
	EXPECT_EQ(2 * page, pages.commited);
	release_pages(&pages);
}

UTEST(Pages, CommitPastReservedFails)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t page = page_size();
	ASSERT_TRUE_MSG(reserve_pages(2 * page, &pages, &err), err.message);
	ASSERT_TRUE_MSG(commit_pages(&pages, page, &err), err.message);

	pages.reserved = page;
	EXPECT_FALSE(commit_pages(&pages, 2 * page, &err));
	EXPECT_TRUE(strstr(err.message, "reserved") != NULL);
	EXPECT_EQ(page, pages.commited);
	pages.reserved = 2 * page;

	release_pages(&pages);
}

UTEST(Pages, ReservesHugeRangeCommitsOnePage)
{
	Error err = { 0 };
	PlatformPages pages = { 0 };
	size_t size_32gb = (size_t)32 << 30;

	ASSERT_TRUE_MSG(reserve_pages(size_32gb, &pages, &err), err.message);
	ASSERT_TRUE_MSG(commit_pages(&pages, 1, &err), err.message);
	pages.base[0] = 0x37;
	EXPECT_EQ(0x37, pages.base[0]);
	EXPECT_EQ(size_32gb, pages.reserved);

	release_pages(&pages);
}

UTEST(PlatformPath, CopiesAndTerminates)
{
	Error err = { 0 };
	char buffer[16] = { 0 };
	ASSERT_TRUE_MSG(
		platform_path(PATH_VIEW("out/a.txt"), CHAR_BUFFER(buffer), &err),
		err.message);
	EXPECT_STREQ("out/a.txt", buffer);
}

UTEST(PlatformPath, CopiesOnlyTheSlice)
{
	Error err = { 0 };
	char buffer[16] = { 0 };
	PathView slice = { .data = "hp 37", .length = 2 };
	ASSERT_TRUE_MSG(
		platform_path(slice, CHAR_BUFFER(buffer), &err), err.message);
	EXPECT_STREQ("hp", buffer);
}

UTEST(PlatformPath, RejectsOneByteTooFew)
{
	Error err = { 0 };
	char buffer[8] = { 0 };

	CharBuffer advertised = { .data = buffer, .capacity = 4 };
	EXPECT_FALSE(platform_path(PATH_VIEW("abcd"), advertised, &err));
	EXPECT_TRUE(strstr(err.message, "capacity") != NULL);
	EXPECT_EQ(0, buffer[0]);
}

UTEST(PlatformPath, AcceptsExactFit)
{
	Error err = { 0 };
	char buffer[4] = { 0 };
	ASSERT_TRUE_MSG(platform_path(PATH_VIEW("abc"), CHAR_BUFFER(buffer), &err),
		err.message);
	EXPECT_STREQ("abc", buffer);
}

UTEST(PlatformPath, RejectsEmbeddedNul)
{
	Error err = { 0 };
	char buffer[8] = "keep";
	EXPECT_FALSE(platform_path(PATH_VIEW("a\0b"), CHAR_BUFFER(buffer), &err));
	EXPECT_TRUE(strstr(err.message, "embedded NUL") != NULL);
	EXPECT_STREQ("keep", buffer);
}

UTEST(PlatformPath, JoinsFitsExactlyAndRefusesOneByteShort)
{
	Error err = { 0 };
	char buffer[10];

	PathView joined = { 0 };

	ASSERT_TRUE_MSG(path_join(PATH_VIEW("out"), PATH_VIEW("x.dll"),
						CHAR_BUFFER(buffer), &joined, &err),
		err.message);
	EXPECT_TRUE(joined.data == buffer);
	EXPECT_EQ((size_t)9, joined.length);
	EXPECT_STREQ("out/x.dll", buffer);

	CharBuffer short_buffer = { .data = buffer, .capacity = 9 };
	buffer[0] = '!';
	joined = (PathView){ 0 };
	EXPECT_FALSE(path_join(
		PATH_VIEW("out"), PATH_VIEW("x.dll"), short_buffer, &joined, &err));
	EXPECT_TRUE(joined.data == NULL);
	EXPECT_EQ('!', buffer[0]);
}

typedef struct IntSpan {
	const int* data;
	size_t count;
} IntSpan;

static bool int_at(IntSpan values, size_t index, int* out)
{
	if (index >= values.count) {
		return false;
	}
	*out = values.data[index];
	return true;
}

UTEST(Spans, IndexMustBeInsideView)
{
	const int scores[] = { 10, 20, 30 };
	IntSpan all = { .data = scores, .count = ARRAY_COUNT(scores) };
	IntSpan first_two = { .data = scores, .count = 2 };
	int score = 0;
	ASSERT_TRUE(int_at(all, 2, &score));
	EXPECT_EQ(30, score);
	EXPECT_FALSE(int_at(first_two, 2, &score));
}

#define TEST_DIR "out/platform_test"

UTEST(Files, CreateDirectoryAcceptsExisting)
{
	Error err = { 0 };
	EXPECT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
	EXPECT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
}

UTEST(Files, CreateDirectoryReportsMissingParent)
{
	Error err = { 0 };
	EXPECT_FALSE(
		create_directory(PATH_VIEW(TEST_DIR "/no_such_parent/child"), &err));
	EXPECT_TRUE(strstr(err.message, "no_such_parent") != NULL);
}

UTEST(Files, CreateFileThenClose)
{
	Error err = { 0 };
	PlatformFile file = { 0 };
	ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
	ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/create.txt"), &file, &err),
		err.message);
	EXPECT_TRUE_MSG(close_file(&file, &err), err.message);
}

UTEST(Files, CreateFileReportsMissingDirectory)
{
	Error err = { 0 };
	PlatformFile file = { 0 };
	EXPECT_FALSE(create_file(
		PATH_VIEW(TEST_DIR "/no_such_dir/create.txt"), &file, &err));
	EXPECT_TRUE(strstr(err.message, "no_such_dir") != NULL);
}

UTEST(Files, WriteFileWriteAllBytes)
{
	Error err = { 0 };
	PlatformFile file = { 0 };
	EXPECT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
	ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/write.txt"), &file, &err),
		err.message);
	ASSERT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 37"), &err), err.message);
	EXPECT_TRUE_MSG(close_file(&file, &err), err.message);
}

UTEST(Files, OpenFileReportsMissingFile)
{
	Error err = { 0 };
	PlatformFile file = { 0 };
	EXPECT_FALSE(open_file(PATH_VIEW(TEST_DIR "/missing.txt"), &file, &err));
	EXPECT_TRUE(strstr(err.message, "missing.txt") != NULL);
}

UTEST(Files, OpenFileUsesOnlyTheSlice)
{
	Error err = { 0 };
	PlatformFile file = { 0 };
	EXPECT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
	ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/slice.txt"), &file, &err),
		err.message);

	const char* text = TEST_DIR "/slice.txt and more";
	PathView path = { .data = text, .length = strlen(TEST_DIR "/slice.txt") };
	PathView ambiguous = PATH_VIEW(TEST_DIR "/slice.txt\0suffix");
	EXPECT_FALSE(open_file(ambiguous, &file, &err));
	EXPECT_TRUE(strstr(err.message, "embedded NUL") != NULL);
}

UTEST(Files, ReadFileReadsWhatWasWritten)
{
	Error err = { 0 };
	PlatformFile file = { 0 };
	char path_storage[64];
	PathView path = { 0 };

	ASSERT_TRUE_MSG(path_join(PATH_VIEW(TEST_DIR), PATH_VIEW("round_trip.txt"),
						CHAR_BUFFER(path_storage), &path, &err),
		err.message);

	ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
	ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
	ASSERT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 37"), &err), err.message);
	ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

	unsigned char buffer[64] = { 0 };
	ByteView contents = { 0 };

	ASSERT_TRUE_MSG(open_file(path, &file, &err), err.message);
	ASSERT_TRUE_MSG(
		read_file(&file, BYTE_BUFFER(buffer), &contents, &err), err.message);
	EXPECT_TRUE_MSG(close_file(&file, &err), err.message);

	ASSERT_EQ((size_t)5, contents.length);
	EXPECT_EQ(0, memcmp(contents.data, "hp 37", contents.length));
}
