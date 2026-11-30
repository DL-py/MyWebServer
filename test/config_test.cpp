#include "config/config.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

namespace
{
const char* const kConfigText =
    "test = {\n"
    "  q_k = \"1K\";\n"
    "  q_m = \"32M\";\n"
    "  q_g = \"1G\";\n"
    "  q_num = 4096;\n"
    "  t_s = \"15s\";\n"
    "  t_m = \"20m\";\n"
    "  t_h = \"1h\";\n"
    "  t_d = \"1d\";\n"
    "  bad_q = \"10X\";\n"
    "  over_q = \"4096M\";\n"
    "  bad_t = \"10x\";\n"
    "};\n";

class ConfigTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        char templ[] = "/tmp/config_test_XXXXXX";
        char* dir = mkdtemp(templ);
        ASSERT_NE(dir, nullptr);
        dir_ = dir;
        path_ = dir_ + "/test.cfg";

        FILE* file = fopen(path_.c_str(), "w");
        ASSERT_NE(file, nullptr);
        fputs(kConfigText, file);
        fclose(file);
    }

    void TearDown() override
    {
        if (!path_.empty())
        {
            std::remove(path_.c_str());
        }
        if (!dir_.empty())
        {
            rmdir(dir_.c_str());
        }
    }

    std::string dir_;
    std::string path_;
};
}  // namespace

TEST_F(ConfigTest, QuantitySuffixes)
{
    MyConfig cfg;
    ASSERT_EQ(cfg.initConfig(path_), 0);
    int value = 0;
    ASSERT_TRUE(cfg.getQuantityValue("test.q_k", value));
    EXPECT_EQ(value, 1024);
    ASSERT_TRUE(cfg.getQuantityValue("test.q_m", value));
    EXPECT_EQ(value, 32 * 1024 * 1024);
    ASSERT_TRUE(cfg.getQuantityValue("test.q_g", value));
    EXPECT_EQ(value, 1024 * 1024 * 1024);
}

TEST_F(ConfigTest, QuantityNumericPassthrough)
{
    MyConfig cfg;
    ASSERT_EQ(cfg.initConfig(path_), 0);
    int value = 0;
    ASSERT_TRUE(cfg.getQuantityValue("test.q_num", value));
    EXPECT_EQ(value, 4096);
}

TEST_F(ConfigTest, QuantityRejectsBadSuffixAndOverflow)
{
    MyConfig cfg;
    ASSERT_EQ(cfg.initConfig(path_), 0);
    int value = 0;
    EXPECT_FALSE(cfg.getQuantityValue("test.bad_q", value));
    EXPECT_FALSE(cfg.getQuantityValue("test.over_q", value));
}

TEST_F(ConfigTest, TimeSuffixes)
{
    MyConfig cfg;
    ASSERT_EQ(cfg.initConfig(path_), 0);
    int value = 0;
    ASSERT_TRUE(cfg.getTimeValue("test.t_s", value));
    EXPECT_EQ(value, 15);
    ASSERT_TRUE(cfg.getTimeValue("test.t_m", value));
    EXPECT_EQ(value, 20 * 60);
    ASSERT_TRUE(cfg.getTimeValue("test.t_h", value));
    EXPECT_EQ(value, 60 * 60);
    ASSERT_TRUE(cfg.getTimeValue("test.t_d", value));
    EXPECT_EQ(value, 24 * 60 * 60);
}

TEST_F(ConfigTest, TimeRejectsBadSuffix)
{
    MyConfig cfg;
    ASSERT_EQ(cfg.initConfig(path_), 0);
    int value = 0;
    EXPECT_FALSE(cfg.getTimeValue("test.bad_t", value));
}

TEST_F(ConfigTest, MissingPathReturnsFalse)
{
    MyConfig cfg;
    ASSERT_EQ(cfg.initConfig(path_), 0);
    int value = 0;
    EXPECT_FALSE(cfg.getQuantityValue("test.does_not_exist", value));
    EXPECT_FALSE(cfg.getTimeValue("test.does_not_exist", value));
}
