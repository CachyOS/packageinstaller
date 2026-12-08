// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/names.hpp"

#include <string>
#include <string_view>

using namespace std::string_view_literals;
using pi::utils::is_package_name;
using pi::utils::is_plain_name;
using pi::utils::is_repo_target;
using pi::utils::kLocalFileName;
using pi::utils::kPackageName;
using pi::utils::kPkgbase;

TEST_CASE("is_plain_name")
{
    SECTION("accepted")
    {
        CHECK(is_package_name("linux-cachyos"sv));
        CHECK(is_package_name("lib32-gcc-libs"sv));
        CHECK(is_package_name("python3.12"sv));
        CHECK(is_package_name("gtk+"sv));
        CHECK(is_package_name("foo_bar"sv));
        CHECK(is_package_name("foo@bar"sv));
        CHECK(is_package_name("Qt6-Base"sv));
        CHECK(is_package_name("0ad"sv));
        CHECK(is_plain_name("paru-bin"sv, kPkgbase));
    }
    SECTION("leading dot or dash")
    {
        CHECK_FALSE(is_package_name("-rf"sv));
        CHECK_FALSE(is_package_name("--sync"sv));
        CHECK_FALSE(is_package_name("."sv));
        CHECK_FALSE(is_package_name(".."sv));
        CHECK_FALSE(is_package_name(".hidden"sv));
    }
    SECTION("path parts")
    {
        CHECK_FALSE(is_package_name("../x"sv));
        CHECK_FALSE(is_package_name("a/b"sv));
        CHECK_FALSE(is_package_name("a/b/c"sv));
        CHECK_FALSE(is_package_name("/etc/passwd"sv));
        CHECK_FALSE(is_package_name("file:///etc/passwd"sv));
        CHECK_FALSE(is_package_name("~root"sv));
    }
    SECTION("empty")
    {
        CHECK_FALSE(is_package_name(""sv));
        CHECK_FALSE(is_plain_name(""sv, kPkgbase));
    }
    SECTION("size limits")
    {
        CHECK(is_package_name(std::string(255, 'a')));
        CHECK_FALSE(is_package_name(std::string(256, 'a')));
        CHECK(is_plain_name(std::string(128, 'a'), kPkgbase));
        CHECK_FALSE(is_plain_name(std::string(129, 'a'), kPkgbase));
    }
    SECTION("upper case only where allowed")
    {
        CHECK(is_plain_name("Foo"sv, kPackageName));
        CHECK_FALSE(is_plain_name("Foo"sv, kPkgbase));
    }
    SECTION("local file name")
    {
        CHECK(is_plain_name(std::string(128, 'a'), kLocalFileName));
        CHECK_FALSE(is_plain_name(std::string(129, 'a'), kLocalFileName));
        CHECK(is_plain_name("Fix-Build.patch"sv, kLocalFileName));
        CHECK(is_plain_name("foo@1.install"sv, kLocalFileName));
        CHECK_FALSE(is_plain_name(".hidden"sv, kLocalFileName));
        CHECK_FALSE(is_plain_name("-rf"sv, kLocalFileName));
    }
    SECTION("utf-8")
    {
        CHECK_FALSE(is_package_name("caf\xc3\xa9"sv));
        CHECK_FALSE(is_package_name("\xe2\x80\x8bpacman"sv));
        CHECK_FALSE(is_package_name("\xff"sv));
    }
    SECTION("control characters and blanks")
    {
        CHECK_FALSE(is_package_name("foo\nbar"sv));
        CHECK_FALSE(is_package_name("foo\tbar"sv));
        CHECK_FALSE(is_package_name("foo bar"sv));
        CHECK_FALSE(is_package_name("foo\x1b[31m"sv));
        CHECK_FALSE(is_package_name("foo\0bar"sv));
        CHECK_FALSE(is_package_name("foo;rm"sv));
        CHECK_FALSE(is_package_name("$(id)"sv));
    }
}

TEST_CASE("is_repo_target")
{
    SECTION("accepted")
    {
        CHECK(is_repo_target("firefox"sv));
        CHECK(is_repo_target("cachyos/linux-cachyos"sv));
    }
    SECTION("refused")
    {
        CHECK_FALSE(is_repo_target("a/b/c"sv));
        CHECK_FALSE(is_repo_target("../x"sv));
        CHECK_FALSE(is_repo_target("/x"sv));
        CHECK_FALSE(is_repo_target("x/"sv));
        CHECK_FALSE(is_repo_target("core/-rf"sv));
        CHECK_FALSE(is_repo_target("-core/x"sv));
        CHECK_FALSE(is_repo_target(""sv));
        CHECK_FALSE(is_repo_target("core/"sv));
    }
}

TEST_CASE("github names")
{
    using pi::utils::is_github_owner;
    using pi::utils::is_github_repo;
    CHECK(is_github_owner("cachyos"sv));
    CHECK(is_github_owner("a-b"sv));
    CHECK(is_github_owner("0"sv));
    CHECK(is_github_owner(std::string(39, 'a')));
    CHECK_FALSE(is_github_owner(std::string(40, 'a')));
    CHECK_FALSE(is_github_owner("-a"sv));
    CHECK_FALSE(is_github_owner("a_b"sv));
    CHECK_FALSE(is_github_owner("a.b"sv));
    CHECK_FALSE(is_github_owner("o/x"sv));
    CHECK_FALSE(is_github_owner("ow ner"sv));
    CHECK_FALSE(is_github_owner("owner\n"sv));
    CHECK_FALSE(is_github_owner(""sv));

    CHECK(is_github_repo("my.repo"sv));
    CHECK(is_github_repo("_a-b.c"sv));
    CHECK(is_github_repo(".github"sv));
    CHECK(is_github_repo("..."sv));
    CHECK(is_github_repo(std::string(100, 'a')));
    CHECK_FALSE(is_github_repo(std::string(101, 'a')));
    CHECK_FALSE(is_github_repo("."sv));
    CHECK_FALSE(is_github_repo(".."sv));
    CHECK_FALSE(is_github_repo("../e"sv));
    CHECK_FALSE(is_github_repo("r\n"sv));
    CHECK_FALSE(is_github_repo("caf\xc3\xa9"sv));
    CHECK_FALSE(is_github_repo(""sv));
}

TEST_CASE("is_plain_file_name")
{
    using pi::utils::is_plain_file_name;
    CHECK(is_plain_file_name("App (1).AppImage"sv));
    CHECK(is_plain_file_name("\xc3\xa4pfel"sv));
    CHECK(is_plain_file_name(".hidden"sv));
    CHECK(is_plain_file_name("..."sv));
    CHECK(is_plain_file_name("-rf"sv));
    CHECK_FALSE(is_plain_file_name(""sv));
    CHECK_FALSE(is_plain_file_name("."sv));
    CHECK_FALSE(is_plain_file_name(".."sv));
    CHECK_FALSE(is_plain_file_name("a/b"sv));
    CHECK_FALSE(is_plain_file_name("../x"sv));
    CHECK_FALSE(is_plain_file_name("a\0b"sv));
}

TEST_CASE("is_desktop_action_name")
{
    using pi::utils::is_desktop_action_name;
    CHECK(is_desktop_action_name("New-Window"sv));
    CHECK(is_desktop_action_name("2"sv));
    CHECK_FALSE(is_desktop_action_name(""sv));
    CHECK_FALSE(is_desktop_action_name("New Window"sv));
    CHECK_FALSE(is_desktop_action_name("a]"sv));
    CHECK_FALSE(is_desktop_action_name("a_b"sv));
    CHECK_FALSE(is_desktop_action_name("a\n"sv));
}

TEST_CASE("safe_name")
{
    using pi::utils::is_safe_name;
    using pi::utils::safe_name;
    CHECK_EQ(safe_name("My App (1).AppImage"sv), "My_App__1_.AppImage");
    CHECK_EQ(safe_name("../../.bashrc"sv), "_.._.bashrc");
    CHECK_EQ(safe_name("-rf"sv), "rf");
    CHECK_EQ(safe_name("a/b"sv), "a_b");
    CHECK_EQ(safe_name("..."sv), "");
    CHECK_EQ(safe_name("-.-a"sv), "a");
    CHECK_EQ(safe_name(""sv), "");
    CHECK_EQ(safe_name("a\0b\n"sv), "a_b_");
    CHECK_EQ(safe_name(std::string(200, 'a')), std::string(120, 'a'));
    CHECK_EQ(safe_name("." + std::string(200, 'a')), std::string(120, 'a'));
    SECTION("one underscore per UTF-16 unit")
    {
        CHECK_EQ(safe_name("caf\xc3\xa9"sv), "caf_");
        CHECK_EQ(safe_name("\xe9\x8c\xb2\xe7\x94\xbb"sv), "__");
        CHECK_EQ(safe_name("a\xf0\x9f\x8d\x8e"sv), "a__");
        CHECK_EQ(safe_name("a\xff\xfe"sv), "a__");
        CHECK_EQ(safe_name("a\xf0"sv), "a__");
        CHECK_EQ(safe_name("a\x80\x80"sv), "a");
        CHECK_EQ(safe_name(".\x80-\x80.x"sv), "x");
        CHECK_EQ(safe_name(std::string(119, 'a') + "\xf0\x9f\x8d\x8e"), std::string(119, 'a') + '_');
    }
    SECTION("is_safe_name")
    {
        CHECK(is_safe_name("My_App.AppImage"sv));
        CHECK(is_safe_name(""sv));
        CHECK(is_safe_name(std::string(120, 'a')));
        CHECK_FALSE(is_safe_name(std::string(121, 'a')));
        CHECK_FALSE(is_safe_name(".a"sv));
        CHECK_FALSE(is_safe_name("-a"sv));
        CHECK_FALSE(is_safe_name("a b"sv));
        CHECK_FALSE(is_safe_name("caf\xc3\xa9"sv));
        for (const auto name : {"My App (1).AppImage"sv, "../x"sv, "\xc3\xa4"sv, "-a"sv}) {
            CHECK(is_safe_name(safe_name(name)));
        }
    }
}

TEST_CASE("strip_pkg_version")
{
    using pi::utils::strip_pkg_version;
    CHECK_EQ(strip_pkg_version("bar-1.0-1"sv), "bar"sv);
    CHECK_EQ(strip_pkg_version("pipewire-jack-1:1.2.7-1"sv), "pipewire-jack"sv);
    CHECK_EQ(strip_pkg_version("long-installed-package-name-1.0.0-1"sv), "long-installed-package-name"sv);
    CHECK_FALSE(strip_pkg_version("wine"sv).has_value());
    CHECK_FALSE(strip_pkg_version("foo-1.0"sv).has_value());
    CHECK_FALSE(strip_pkg_version("-1.0-1"sv).has_value());
    CHECK_FALSE(strip_pkg_version("foo--1"sv).has_value());
    CHECK_FALSE(strip_pkg_version("foo-1.0-"sv).has_value());
}

static_assert(is_repo_target("extra/firefox"));
static_assert(pi::utils::is_github_owner("o"));
static_assert(!pi::utils::is_github_repo(".."));
static_assert(pi::utils::safe_name("a b") == "a_b");
static_assert(!is_package_name("-x"));
static_assert(pi::utils::strip_pkg_version("wine-11.22-1") == "wine");
