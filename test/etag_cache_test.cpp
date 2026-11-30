#include "http_utils/etag_cache.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

class ETagCacheTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        char templ[] = "/tmp/etag_gen_test_XXXXXX";
        char* dir = mkdtemp(templ);
        ASSERT_NE(dir, nullptr);
        dir_ = dir;
    }

    void TearDown() override
    {
        for (const auto& path : files_)
        {
            std::remove(path.c_str());
        }
        if (!dir_.empty())
        {
            rmdir(dir_.c_str());
        }
    }

    std::string writeFile(const std::string& name, const std::string& content)
    {
        const std::string path = dir_ + "/" + name;
        FILE* file = fopen(path.c_str(), "wb");
        if (file == nullptr)
        {
            return std::string();
        }
        fwrite(content.data(), 1, content.size(), file);
        fclose(file);
        files_.push_back(path);
        return path;
    }

    std::string dir_;
    std::vector<std::string> files_;
};

TEST_F(ETagCacheTest, EtagIsQuotedAndStable)
{
    const std::string path = writeFile("stable.txt", "alpha");
    ASSERT_FALSE(path.empty());
    struct stat st;
    ASSERT_EQ(stat(path.c_str(), &st), 0);

    ETagCache& cache = ETagCache::instance();
    const std::string first = cache.etagFor(path, st);
    ASSERT_FALSE(first.empty());
    EXPECT_EQ(first.front(), '"');
    EXPECT_EQ(first.back(), '"');
    EXPECT_EQ(first.size(), 18u);
    EXPECT_EQ(cache.etagFor(path, st), first);
}

TEST_F(ETagCacheTest, EtagChangesWhenContentChanges)
{
    const std::string path = writeFile("changing.txt", "alpha");
    ASSERT_FALSE(path.empty());
    struct stat st1;
    ASSERT_EQ(stat(path.c_str(), &st1), 0);
    const std::string first = ETagCache::instance().etagFor(path, st1);
    ASSERT_FALSE(first.empty());

    /* different size forces a cache-key miss and a re-hash */
    ASSERT_FALSE(writeFile("changing.txt", "alphabeta").empty());
    struct stat st2;
    ASSERT_EQ(stat(path.c_str(), &st2), 0);
    const std::string second = ETagCache::instance().etagFor(path, st2);
    ASSERT_FALSE(second.empty());
    EXPECT_NE(first, second);
}

TEST_F(ETagCacheTest, MissingFileReturnsEmpty)
{
    struct stat st;
    memset(&st, 0, sizeof(st));
    EXPECT_EQ(ETagCache::instance().etagFor(dir_ + "/missing.txt", st), "");
}
