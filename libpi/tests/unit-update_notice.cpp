// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/update_notice.hpp"

#include <string>
#include <string_view>
#include <vector>

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

using namespace std::string_view_literals;
using pi::update_notice::Message;

namespace {

/// The object the server sends, escaped by a real JSON writer.
auto json(std::string_view id, std::string_view body) -> std::string {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer{buffer};
    writer.StartObject();
    writer.Key("id");
    writer.String(id.data(), static_cast<rapidjson::SizeType>(id.size()));
    writer.Key("body");
    writer.String(body.data(), static_cast<rapidjson::SizeType>(body.size()));
    writer.EndObject();
    return {buffer.GetString(), buffer.GetSize()};
}

}  // namespace

TEST_CASE("parse")
{
    using pi::update_notice::parse;

    SECTION("answers")
    {
        CHECK(parse(json("2130f114-3924"sv, "Remove foo first.\nThen update."sv)) == Message{.id = "2130f114-3924", .body = "Remove foo first.\nThen update."});
        // line breaks that arrive still escaped
        CHECK(parse(json("1"sv, "one\\ntwo\n"sv))->body == "one\ntwo\n");
        // other keys and their order do not matter
        CHECK(parse(R"({"created":5,"body":"text","id":"7"})"sv)->id == "7");
        // nothing is cut off
        CHECK(parse(json("1"sv, std::string(20000, 'x')))->body.size() == 20000);
    }
    SECTION("no notice")
    {
        for (const auto& answer : std::vector<std::string>{"No notice found", "{}", R"({"id":"1"})", R"({"body":"text"})",
                 json("1", ""), R"({"id":5,"body":["text"]})"}) {
            CAPTURE(answer);
            const auto notice = parse(answer);
            REQUIRE(notice.has_value());
            CHECK(notice->id.empty());
        }
    }
    SECTION("unusable answers")
    {
        // these must not be taken for "there is no notice"
        CHECK_FALSE(parse(""sv));
        CHECK_FALSE(parse("<html>502</html>"sv));
        CHECK_FALSE(parse(R"({"id":"1","body":"cut o)"sv));
        CHECK_FALSE(parse(R"([{"id":"1","body":"text"}])"sv));
        CHECK_FALSE(parse("{\"id\":\"1\",\"body\":\"\xff\"}"sv));
    }
    SECTION("notice body whitespace is preserved")
    {
        for (const auto body : {"  "sv, "\tindented\n"sv, "\xc2\xa0text\xe3\x80\x80\xe2\x80\xa8"sv, "\xe3\x80\x80"sv}) {
            const auto notice = parse(json("1"sv, body));
            REQUIRE(notice);
            CHECK(notice->id == "1");
            CHECK(notice->body == body);
        }
    }
    SECTION("a repeated key keeps its last value, as in QJsonObject")
    {
        CHECK(parse(R"({"id":"1","body":"a","id":"2"})"sv)->id == "2");
        CHECK(parse(R"({"id":"1","body":"a","body":5})"sv)->id.empty());
    }
}

TEST_CASE("read")
{
    using pi::update_notice::read;
    constexpr auto notice = R"({"id": "7", "body": "Read this."})"sv;
    CHECK(read(false, notice)->id == "7");
    for (const bool not_found : {false, true}) {
        CAPTURE(not_found);
        CHECK(read(not_found, "No notice found"sv) == Message{});
        CHECK_FALSE(read(not_found, "No notice found\n"sv));
        CHECK_FALSE(read(not_found, " No notice found"sv));
    }
    // a missing page, also one that is JSON, and a notice under that status are no answer
    CHECK_FALSE(read(true, "<html>Not Found</html>"sv));
    CHECK_FALSE(read(true, R"({"detail": "Not Found"})"sv));
    CHECK_FALSE(read(true, notice));
    CHECK_FALSE(read(true, ""sv));
}

TEST_CASE("pending")
{
    using pi::update_notice::pending;
    const Message notice{.id = "2130f114", .body = "text"};
    CHECK(pending(notice, ""sv));
    CHECK(pending(notice, "another"sv));
    CHECK_FALSE(pending(notice, "2130f114"sv));
    // pacman compares the whole file
    CHECK(pending(notice, "2130f114\n"sv));
    CHECK_FALSE(pending({}, ""sv));
}

TEST_CASE("applies")
{
    using pi::update_notice::applies;
    CHECK(applies(std::vector<std::string>{"core", "cachyos-v3"}));
    CHECK(applies(std::vector<std::string>{"my-cachyos"}));
    CHECK_FALSE(applies(std::vector<std::string>{"core", "extra"}));
    CHECK_FALSE(applies({}));
}
