#include "etag_cache.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

class ETagCacheBoundTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        char templ[] = "/tmp/etag_cache_test_XXXXXX";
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

    std::string pathFor(const std::string& name) const
    {
        return dir_ + "/" + name;
    }

    void writeFile(const std::string& path, const char* content)
    {
        FILE* f = fopen(path.c_str(), "w");
        ASSERT_NE(f, nullptr) << path;
        fputs(content, f);
        fclose(f);
        files_.push_back(path);
    }

    std::string dir_;
    std::vector<std::string> files_;
};

TEST_F(ETagCacheBoundTest, IndexStaysBounded)
{
    ETagCache& cache = ETagCache::instance();
    const std::size_t maxEntries = ETagCache::MAX_ENTRIES;
    ASSERT_GT(maxEntries, 0u);

    const std::string firstPath = pathFor("first.txt");
    writeFile(firstPath, "alpha");
    struct stat st;
    ASSERT_EQ(stat(firstPath.c_str(), &st), 0);
    const std::string first = cache.etagFor(firstPath, st);
    ASSERT_FALSE(first.empty());

    for (int i = 0; i < static_cast<int>(maxEntries) + 500; ++i)
    {
        const std::string path = pathFor("f" + std::to_string(i) + ".txt");
        writeFile(path, "x");
        struct stat s2;
        ASSERT_EQ(stat(path.c_str(), &s2), 0);
        EXPECT_FALSE(cache.etagFor(path, s2).empty());
        std::remove(path.c_str());
    }

    EXPECT_LE(cache.entryCount(), maxEntries);

    EXPECT_EQ(cache.etagFor(firstPath, st), first);
    EXPECT_LE(cache.entryCount(), maxEntries);

    const std::size_t before = cache.entryCount();
    for (int i = 0; i < 100; ++i)
    {
        cache.etagFor(firstPath, st);
    }
    EXPECT_EQ(cache.entryCount(), before);
}
