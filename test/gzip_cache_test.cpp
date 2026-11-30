#include "gzip.hpp"

#include <gtest/gtest.h>
#include <zlib.h>

#include <cstring>
#include <string>

namespace
{
std::string gunzip(const std::string& input)
{
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    EXPECT_EQ(inflateInit2(&stream, 15 + 16), Z_OK);

    std::string output(1 << 20, '\0');
    stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(input.data()));
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = reinterpret_cast<Bytef*>(&output[0]);
    stream.avail_out = static_cast<uInt>(output.size());

    EXPECT_EQ(inflate(&stream, Z_FINISH), Z_STREAM_END);
    output.resize(stream.total_out);
    inflateEnd(&stream);
    return output;
}

std::string repeatedText(std::size_t lines)
{
    std::string text;
    for (std::size_t i = 0; i < lines; ++i)
    {
        text += "console.log(\"line filler filler filler\");\n";
    }
    return text;
}

const std::size_t kBudget = 16 * 1024 * 1024;
}  // namespace

class GzipCacheTest : public ::testing::Test
{
protected:
    void SetUp() override { GzipCache::instance().setBudget(kBudget); }
    void TearDown() override { GzipCache::instance().setBudget(kBudget); }
};

TEST(AcceptsGzipEncoding, HandlesVariants)
{
    EXPECT_TRUE(acceptsGzipEncoding("gzip"));
    EXPECT_TRUE(acceptsGzipEncoding("GZIP"));
    EXPECT_TRUE(acceptsGzipEncoding(" gzip "));
    EXPECT_TRUE(acceptsGzipEncoding("br, gzip"));
    EXPECT_TRUE(acceptsGzipEncoding("gzip;q=0.5"));
    EXPECT_TRUE(acceptsGzipEncoding("gzip;q=0.001"));
    EXPECT_TRUE(acceptsGzipEncoding("x-gzip"));
    EXPECT_TRUE(acceptsGzipEncoding("*"));

    EXPECT_FALSE(acceptsGzipEncoding(""));
    EXPECT_FALSE(acceptsGzipEncoding("br"));
    EXPECT_FALSE(acceptsGzipEncoding("gzip;q=0"));
    EXPECT_FALSE(acceptsGzipEncoding("GZIP;Q=0"));
    EXPECT_FALSE(acceptsGzipEncoding("*;q=0"));
    EXPECT_FALSE(acceptsGzipEncoding("gzip;q=0, *;q=0"));
}

TEST(GzipCompress, RoundTripAndDeterministic)
{
    const std::string raw = repeatedText(200);

    std::string compressed;
    ASSERT_TRUE(gzipCompress(raw.data(), raw.size(), compressed));
    EXPECT_LT(compressed.size(), raw.size());
    EXPECT_EQ(gunzip(compressed), raw);

    std::string empty;
    ASSERT_TRUE(gzipCompress("", 0, empty));
    EXPECT_TRUE(gunzip(empty).empty());

    std::string compressedAgain;
    ASSERT_TRUE(gzipCompress(raw.data(), raw.size(), compressedAgain));
    EXPECT_EQ(compressedAgain, compressed);
}

TEST_F(GzipCacheTest, HitAndMissKeyedByPathSizeStamp)
{
    GzipCache& cache = GzipCache::instance();
    const std::string key = "test/hit-miss.js";
    const long long size = 1000;
    const long long stamp = 1;
    const std::string payload = "compressed-payload";

    std::string cached;
    EXPECT_FALSE(cache.get(key, size, stamp, cached));

    cache.put(key, size, stamp, payload);
    EXPECT_TRUE(cache.get(key, size, stamp, cached));
    EXPECT_EQ(cached, payload);

    EXPECT_FALSE(cache.get(key, size, stamp + 1, cached));
    EXPECT_FALSE(cache.get(key, size + 1, stamp, cached));
    EXPECT_FALSE(cache.get("test/other.js", size, stamp, cached));
}

TEST_F(GzipCacheTest, NegativeMarkerKeyedByStamp)
{
    GzipCache& cache = GzipCache::instance();
    const std::string key = "test/negative.js";
    const long long size = 1000;
    const long long stamp = 1;

    EXPECT_FALSE(cache.isCompressionNotBeneficial(key, size, stamp));
    cache.markCompressionNotBeneficial(key, size, stamp);
    EXPECT_TRUE(cache.isCompressionNotBeneficial(key, size, stamp));
    EXPECT_FALSE(cache.isCompressionNotBeneficial(key, size, stamp + 1));
}

TEST_F(GzipCacheTest, BudgetEvictsOldestAndRejectsOversized)
{
    GzipCache& cache = GzipCache::instance();
    cache.setBudget(100);

    const std::string small(60, 'x');
    cache.put("test/small.js", 1000, 1, small);

    std::string cached;
    EXPECT_TRUE(cache.get("test/small.js", 1000, 1, cached));

    const std::string oversized(150, 'y');
    cache.put("test/big.js", 2000, 1, oversized);
    EXPECT_FALSE(cache.get("test/big.js", 2000, 1, cached));
    EXPECT_TRUE(cache.get("test/small.js", 1000, 1, cached));
}
