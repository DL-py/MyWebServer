#include "handler/cgi_exec_args.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>

TEST(CgiExecArgs, EnvAndArgvLayout)
{
    CgiExecArgs args = buildCgiExecArgs("/tmp/x.cgi", "POST", "5");

    ASSERT_EQ(args.envp.size(), 7u);
    EXPECT_STREQ(args.envp[0], "CONTENT_LENGTH=5");
    EXPECT_STREQ(args.envp[1], "REQUEST_METHOD=POST");
    EXPECT_STREQ(args.envp[2], "Is_Repeat=0");
    EXPECT_STREQ(args.envp[3], "IsCorrect=0");
    EXPECT_STREQ(args.envp[4], "LANG=C.UTF-8");
    EXPECT_STREQ(args.envp[5], "PYTHONIOENCODING=utf-8");
    EXPECT_EQ(args.envp[6], nullptr);

    ASSERT_EQ(args.argv.size(), 3u);
    EXPECT_STREQ(args.argv[0], "/tmp/x.cgi");
    EXPECT_STREQ(args.argv[1], "5");
    EXPECT_EQ(args.argv[2], nullptr);
}

TEST(CgiExecArgs, MoveKeepsPointersValid)
{
    CgiExecArgs original = buildCgiExecArgs("/tmp/y.cgi", "GET", "0");
    CgiExecArgs moved = std::move(original);

    ASSERT_EQ(moved.envp.size(), 7u);
    ASSERT_EQ(moved.argv.size(), 3u);
    EXPECT_STREQ(moved.argv[0], "/tmp/y.cgi");
    EXPECT_STREQ(moved.argv[1], "0");
    EXPECT_STREQ(moved.envp[0], "CONTENT_LENGTH=0");
    EXPECT_STREQ(moved.envp[1], "REQUEST_METHOD=GET");
}
