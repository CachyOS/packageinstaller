// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"
#include "test_temp_root.hpp"

#include "pi/file_utils.hpp"

#include <sys/stat.h>

#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

using namespace std::string_view_literals;
using pi::file_utils::Links;
using pi::file_utils::read_head;
using pi::file_utils::read_whole_file;
using pi::tests::TempRoot;

TEST_CASE("read_whole_file with size cap")
{
    TempRoot root{"pi-file-utils-capped"};
    const auto path   = (root.path() / "file").string();
    const auto target = (root.path() / "target").string();
    const auto link   = (root.path() / "link").string();

    SECTION("regular file")
    {
        REQUIRE(pi::file_utils::write_file(path, "line1\nline2\n"sv));
        const auto text = read_whole_file(path, 64, Links::Refuse);
        REQUIRE(text.has_value());
        CHECK_EQ(*text, "line1\nline2\n");
    }
    SECTION("empty file is not an error")
    {
        REQUIRE(pi::file_utils::write_file(path, ""sv));
        const auto text = read_whole_file(path, 64, Links::Refuse);
        REQUIRE(text.has_value());
        CHECK(text->empty());
    }
    SECTION("exactly the cap")
    {
        REQUIRE(pi::file_utils::write_file(path, std::string(4096, 'x')));
        CHECK_EQ(read_whole_file(path, 4096, Links::Refuse).value_or(""), std::string(4096, 'x'));
    }
    SECTION("larger than a read chunk")
    {
        auto content    = std::string(100'000, 'x');
        content[50'000] = '\0';
        REQUIRE(pi::file_utils::write_file(path, content));
        CHECK_EQ(read_whole_file(path, content.size(), Links::Refuse).value_or(""), content);
    }
    SECTION("oversized")
    {
        REQUIRE(pi::file_utils::write_file(path, std::string(4097, 'x')));
        const auto text = read_whole_file(path, 4096, Links::Refuse);
        REQUIRE_FALSE(text.has_value());
        CHECK_EQ(text.error().code, pi::ErrorCode::InvalidArgument);
    }
    SECTION("procfs size is zero even when its contents exceed the cap")
    {
        constexpr auto status_path = "/proc/self/status"sv;
        CHECK_EQ(read_head(status_path, 4, Links::Follow).value_or(""), "Name");
        const auto text = read_whole_file(status_path, 4, Links::Follow);
        REQUIRE_FALSE(text);
        CHECK_EQ(text.error().code, pi::ErrorCode::InvalidArgument);
    }
    SECTION("symlink refused")
    {
        REQUIRE(pi::file_utils::write_file(target, "secret"sv));
        std::filesystem::create_symlink(target, link);
        CHECK_FALSE(read_whole_file(link, 64, Links::Refuse).has_value());
    }
    SECTION("symlink followed")
    {
        REQUIRE(pi::file_utils::write_file(target, "shared"sv));
        std::filesystem::create_symlink(target, link);
        CHECK_EQ(read_whole_file(link, 64, Links::Follow).value_or(""), "shared");
    }
    SECTION("dangling symlink")
    {
        std::filesystem::create_symlink(root.path() / "nowhere", link);
        CHECK_FALSE(read_whole_file(link, 64, Links::Refuse).has_value());
        CHECK_FALSE(read_whole_file(link, 64, Links::Follow).has_value());
    }
    SECTION("symlink to an oversized file")
    {
        REQUIRE(pi::file_utils::write_file(target, std::string(65, 'x')));
        std::filesystem::create_symlink(target, link);
        CHECK_FALSE(read_whole_file(link, 64, Links::Follow).has_value());
    }
    SECTION("directory")
    {
        const auto text = read_whole_file(root.path().string(), 64, Links::Follow);
        REQUIRE_FALSE(text.has_value());
        CHECK_EQ(text.error().code, pi::ErrorCode::InvalidArgument);
    }
    SECTION("fifo does not block")
    {
        const auto fifo = (root.path() / "fifo").string();
        REQUIRE_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        CHECK_FALSE(read_whole_file(fifo, 64, Links::Refuse).has_value());
        CHECK_FALSE(read_whole_file(fifo, 64, Links::Follow).has_value());
    }
    SECTION("device")
    {
        CHECK_FALSE(read_whole_file("/dev/zero", 64, Links::Follow).has_value());
    }
    SECTION("missing")
    {
        const auto text = read_whole_file((root.path() / "missing").string(), 64, Links::Follow);
        REQUIRE_FALSE(text.has_value());
        CHECK_EQ(text.error().code, pi::ErrorCode::FileIo);
    }
    SECTION("path slice without a null terminator")
    {
        REQUIRE(pi::file_utils::write_file(path, "slice"sv));
        const auto padded = path + "-not-part-of-the-path";
        CHECK_EQ(read_whole_file(std::string_view{padded}.substr(0, path.size()), 64, Links::Refuse).value_or(""), "slice");
    }
}

TEST_CASE("read_head")
{
    TempRoot root{"pi-file-utils-head"};
    const auto path = (root.path() / "file").string();
    const auto link = (root.path() / "link").string();

    SECTION("the first bytes")
    {
        REQUIRE(pi::file_utils::write_file(path, "\x7f" "ELF\0\0rest"sv));
        CHECK_EQ(read_head(path, 6, Links::Refuse).value_or(""), "\x7f" "ELF\0\0"sv);
    }
    SECTION("shorter file")
    {
        REQUIRE(pi::file_utils::write_file(path, "abc"sv));
        CHECK_EQ(read_head(path, 11, Links::Refuse).value_or("x"), "abc");
        CHECK_EQ(read_head(path, std::numeric_limits<std::size_t>::max(), Links::Refuse).value_or("x"), "abc");
    }
    SECTION("nothing asked for")
    {
        REQUIRE(pi::file_utils::write_file(path, "abc"sv));
        const auto head = read_head(path, 0, Links::Refuse);
        REQUIRE(head);
        CHECK(head->empty());
    }
    SECTION("empty file")
    {
        REQUIRE(pi::file_utils::write_file(path, ""sv));
        const auto head = read_head(path, 11, Links::Refuse);
        REQUIRE(head);
        CHECK(head->empty());
    }
    SECTION("more than a read gives at once")
    {
        const auto content = std::string(200'000, 'y');
        REQUIRE(pi::file_utils::write_file(path, content));
        CHECK_EQ(read_head(path, 150'000, Links::Follow).value_or(""), content.substr(0, 150'000));
    }
    SECTION("links")
    {
        REQUIRE(pi::file_utils::write_file(path, "target"sv));
        std::filesystem::create_symlink(path, link);
        CHECK_FALSE(read_head(link, 3, Links::Refuse));
        CHECK_EQ(read_head(link, 3, Links::Follow).value_or(""), "tar");
    }
    SECTION("not a regular file")
    {
        CHECK_FALSE(read_head(root.path().string(), 3, Links::Follow));
        CHECK_FALSE(read_head("/dev/zero"sv, 3, Links::Follow));
        const auto fifo = (root.path() / "fifo").string();
        REQUIRE_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        CHECK_FALSE(read_head(fifo, 3, Links::Follow));
    }
    SECTION("missing")
    {
        const auto head = read_head((root.path() / "missing").string(), 3, Links::Follow);
        REQUIRE_FALSE(head);
        CHECK_EQ(head.error().code, pi::ErrorCode::FileIo);
    }
}
