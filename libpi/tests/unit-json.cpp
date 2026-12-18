// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/json.hpp"

#include <string>
#include <string_view>

using namespace std::string_view_literals;

TEST_CASE("parse")
{
    SECTION("object and array")
    {
        CHECK(pi::json::parse(R"({"a": 1})"sv)->IsObject());
        CHECK(pi::json::parse("[1, 2]"sv)->IsArray());
    }
    SECTION("not json")
    {
        CHECK_FALSE(pi::json::parse(""sv));
        CHECK_FALSE(pi::json::parse("<html>"sv));
        CHECK_FALSE(pi::json::parse(R"({"a": 1)"sv));
    }
    SECTION("trailing text")
    {
        CHECK_FALSE(pi::json::parse(R"({"a": 1} x)"sv));
        CHECK_FALSE(pi::json::parse("{}\0trailing bytes"sv));
        CHECK(pi::json::parse(R"({"a": "\u0000"})"sv));
        CHECK(pi::json::parse("{}\n"sv));
    }
    SECTION("UTF-8 byte order mark")
    {
        CHECK(pi::json::parse("\xef\xbb\xbf{}"sv));
        CHECK_FALSE(pi::json::parse("\xef{}"sv));
        CHECK_FALSE(pi::json::parse("\xef\xbb{}"sv));
    }
    SECTION("invalid utf-8")
    {
        CHECK_FALSE(pi::json::parse("[\"\xff\"]"sv));
        CHECK(pi::json::parse("[\"caf\xc3\xa9\"]"sv));
        CHECK_FALSE(pi::json::parse(R"(["\ud800"])"sv));
        CHECK(pi::json::parse(R"(["\ud83d\ude00"])"sv));
    }
    SECTION("nesting")
    {
        const auto nested = [](std::size_t depth) { return std::string(depth, '[') + std::string(depth, ']'); };
        CHECK(pi::json::parse(nested(pi::json::kMaxDepth)));
        CHECK_FALSE(pi::json::parse(nested(pi::json::kMaxDepth + 1)));
        CHECK_FALSE(pi::json::parse(std::string(1'000'000, '[')));
        CHECK(pi::json::parse("[\"\\\"" + std::string(1000, '[') + "\\\\\"]"));
        CHECK(pi::json::parse(R"(["\"[[", 1])"sv));
        CHECK_FALSE(pi::json::parse(std::string(pi::json::kMaxDepth, '[') + R"({"key":0})" + std::string(pi::json::kMaxDepth, ']')));
    }
    SECTION("no null terminator needed")
    {
        constexpr auto text = R"({"a": 1}garbage)"sv;
        CHECK(pi::json::parse(text.substr(0, 8)));
    }
}

TEST_CASE("accessors")
{
    const auto doc = pi::json::parse(R"({"s": "x", "n": -3, "u": 7, "big": 1.5, "b": true, "arr": [1, 2], "o": {}})"sv);
    REQUIRE(doc);
    const auto& obj = *doc;

    SECTION("present and of the right type")
    {
        CHECK(pi::json::string(obj["s"]) == "x"sv);
        CHECK(pi::json::string(obj, "s"sv) == "x"sv);
        CHECK(pi::json::owned_string(obj, "s"sv) == std::string{"x"});
        CHECK(pi::json::int64(obj, "n"sv) == -3);
    }
    SECTION("wrong type")
    {
        CHECK_FALSE(pi::json::string(obj["n"]));
        CHECK_FALSE(pi::json::string(obj, "n"sv));
        CHECK_FALSE(pi::json::int64(obj, "s"sv));
        CHECK_FALSE(pi::json::int64(obj, "big"sv));
    }
    SECTION("absent")
    {
        CHECK_FALSE(pi::json::member(obj, "missing"sv));
        CHECK_FALSE(pi::json::string(obj, "missing"sv));
    }
    SECTION("not an object")
    {
        const auto arr = pi::json::parse("[1]"sv);
        CHECK_FALSE(pi::json::member(*arr, "s"sv));
    }
}

TEST_CASE("to_string")
{
    SECTION("round trip")
    {
        const auto doc = pi::json::parse(R"([{"name": "a\"b", "n": 1}])"sv);
        const auto text = pi::json::to_string(*doc);
        CHECK(text.ends_with('\n'));
        const auto again = pi::json::parse(text);
        REQUIRE(again);
        CHECK(*again == *doc);
    }
    SECTION("a number past uint64 writes back the same")
    {
        const auto once = pi::json::to_string(*pi::json::parse("[184467440737099551615, -1.5e300, 0.1]"sv));
        CHECK(pi::json::to_string(*pi::json::parse(once)) == once);
    }
    SECTION("indented by four spaces")
    {
        CHECK(pi::json::to_string(*pi::json::parse("[1]"sv)) == "[\n    1\n]\n");
    }
}
