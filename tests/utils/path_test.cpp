#include <gtest/gtest.h>

#include <86box/path.h>

TEST(Path, CopyRequiresSpaceForTerminator)
{
    char path[4] = "old";

    EXPECT_FALSE(path_copy(path, 0, ""));
    EXPECT_FALSE(path_copy(path, sizeof(path), "abcd"));
    EXPECT_STREQ(path, "old");
    EXPECT_TRUE(path_copy(path, sizeof(path), "abc"));
    EXPECT_STREQ(path, "abc");
}

TEST(Path, JoinIncludesSeparatorAndTerminator)
{
    char path[8] = "old";

    EXPECT_FALSE(path_join(path, 0, "", ""));
    EXPECT_FALSE(path_join(path, sizeof(path), "12345678", ""));
    EXPECT_FALSE(path_join(path, sizeof(path), "1234567", ""));
    EXPECT_FALSE(path_join(path, sizeof(path), "roms", "abc"));
    EXPECT_STREQ(path, "old");
    EXPECT_TRUE(path_join(path, sizeof(path), "roms", "ab"));
    EXPECT_STREQ(path, "roms/ab");
}

TEST(Path, JoinPreservesExistingSeparators)
{
    char path[8];

    ASSERT_TRUE(path_join(path, sizeof(path), "", "/vm"));
    EXPECT_STREQ(path, "/vm");
    ASSERT_TRUE(path_join(path, sizeof(path), "/", "vm"));
    EXPECT_STREQ(path, "/vm");
    ASSERT_TRUE(path_join(path, sizeof(path), "C:\\", "vm"));
    EXPECT_STREQ(path, "C:\\vm");
}

TEST(Path, AppendInPlace)
{
    char path[8] = "vm";

    ASSERT_TRUE(path_join(path, sizeof(path), path, ""));
    EXPECT_STREQ(path, "vm/");
    EXPECT_FALSE(path_join(path, sizeof(path), path, "12345"));
    EXPECT_STREQ(path, "vm/");
    ASSERT_TRUE(path_join(path, sizeof(path), path, "roms"));
    EXPECT_STREQ(path, "vm/roms");
}
