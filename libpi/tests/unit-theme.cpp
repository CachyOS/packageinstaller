// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/json.hpp"
#include "pi/theme.hpp"

#include <array>
#include <string>
#include <string_view>

namespace {

using pi::theme::parse;
using pi::theme::Vendor;

auto standalone() -> std::string {
    constexpr auto palette = R"({
        "window":"#000000", "sidebar":"#112233", "surface":"#223344", "surfaceHover":"#334455", "surfaceAlt":"#445566",
        "border":"#556677", "text":"#667788", "textMuted":"#778899", "accent":"#8899AA", "accentHover":"#99AAbb",
        "accentSoft":"#aabbcc", "onAccent":"#bbccdd", "danger":"#cCDDEE", "dangerSoft":"#ddeeff",
        "warning":"#eeff00", "warningSoft":"#ff0011", "arch":"#123456", "archSoft":"#012345"
    })";
    return std::string{R"({"name":"Été","hint":"A preset","author":"Someone","dark":)"} + palette + R"(,"light":)" + palette + R"(,
        "scrim":"#7f123456",
        "hero":{"stops":["#000000","#abcdEF","#00112233"], "text":"#000001","sub":"#000002",
            "button":"#000003","buttonHover":"#000004","ink":"#000005","image":"builtin:cachyos-pi"}
    })";
}

}  // namespace

TEST_CASE("standalone themes require every appearance field") {
    const auto theme = parse(standalone());
    REQUIRE(theme);
    CHECK(theme->name == "Été");
    CHECK(theme->author == "Someone");
    CHECK(theme->hint == "A preset");
    CHECK(theme->dark.onAccent == 0xffbbccddU);
    CHECK(theme->dark.danger == 0xffccddeeU);
    CHECK(theme->light.warningSoft == 0xffff0011U);
    CHECK(theme->scrim == 0x7f123456U);
    CHECK(theme->hero.stops[1] == 0xffabcdefU);
    CHECK(theme->hero.stops[2] == 0x00112233U);
    CHECK(theme->hero.ink == 0xff000005U);
    CHECK(theme->hero.builtin_icon() == "cachyos-pi");

    auto document = pi::json::parse(standalone());
    REQUIRE(document);
    for (const auto* group : {"", "dark", "light", "hero"}) {
        const auto object = [group](rapidjson::Value& root) -> rapidjson::Value& { return *group ? root[group] : root; };
        for (const auto& member : object(*document).GetObject()) {
            const std::string_view field = member.name.GetString();
            rapidjson::Document copy;
            copy.CopyFrom(*document, copy.GetAllocator());
            object(copy).RemoveMember(member.name);
            const auto result = parse(pi::json::to_string(copy));
            if (field == "hint" || field == "author") {
                CHECK(result);
            } else {
                REQUIRE_FALSE(result);
                CHECK(result.error().context.contains(field));
            }
        }
    }
}

TEST_CASE("overrides change only the supplied appearance fields") {
    auto expected = parse(standalone());
    REQUIRE(expected);
    const Vendor vendors[]{{"summer", *expected}};
    const auto theme = parse(R"({
        "name":"New", "extends":"summer", "dark":{"text":"#123456"}, "light":{"arch":"#abcdef"},
        "hero":{"buttonHover":"#53AbCdEf", "image":"my image.png"}
    })",
        vendors);
    REQUIRE(theme);
    CHECK(theme->name == "New");
    CHECK(theme->hint.empty());
    CHECK(theme->author.empty());
    CHECK(theme->scrim == expected->scrim);

    expected->dark.text        = 0xff123456U;
    expected->light.arch       = 0xffabcdefU;
    expected->hero.buttonHover = 0x53abcdefU;
    expected->hero.image       = "my image.png";
    CHECK(theme->dark == expected->dark);
    CHECK(theme->light == expected->light);
    CHECK(theme->hero == expected->hero);
    CHECK(vendors[0].theme.dark.text == 0xff667788U);
    CHECK(vendors[0].theme.hero.image == "builtin:cachyos-pi");
}

TEST_CASE("only inherited artwork uses the parent directory") {
    Vendor vendors[]{{"classic", {}}};
    vendors[0].theme.hero.image = "art.png";
    const auto inherited        = parse(R"({
        "name":"New", "extends":"classic", "dark":{},
        "hero":{"stops":["#123456","#abcdef","#00112233"]}
    })",
        vendors);
    REQUIRE(inherited);
    CHECK(inherited->hero.image == "art.png");
    CHECK(inherited->hero.builtin_icon().empty());
    CHECK(inherited->hero.imageVendor == "classic");
    CHECK(inherited->hero.stops == std::array{0xff123456U, 0xffabcdefU, 0x00112233U});
    for (const auto* image : {"art.png", "builtin:cachyos-logo", "none"}) {
        const auto local = parse(std::string{R"({"name":"New","extends":"classic","hero":{"image":")"} + image + R"("}})", vendors);
        REQUIRE(local);
        CHECK(local->hero.image == image);
        CHECK(local->hero.imageVendor.empty());
    }
}

TEST_CASE("invalid themes and overrides") {
    const Vendor vendors[]{{"classic", {}}};
    for (const auto* json : {"", "[]", "false", "{", "{}", R"({"name":"Only"})", R"({"extends":"classic"})",
             R"({"name":"  ","extends":"classic"})", R"({"name":"X\u0000Y","extends":"classic"})",
             R"({"name":"X","extends":"unknown"})", R"({"name":"X","extends":true})"}) {
        CAPTURE(json);
        CHECK_FALSE(parse(json, vendors));
    }
    CHECK_FALSE(parse(R"({"name":"X","extends":"classic"})"));

    const auto reject = [&](std::string_view field, const std::string& override_json) {
        CAPTURE(override_json);
        const auto result = parse(R"({"name":"X","extends":"classic",)" + override_json + "}", vendors);
        REQUIRE_FALSE(result);
        CHECK(result.error().context.contains(field));
    };
    reject("name", R"("name":"Y")");
    reject("extends", R"("extends":"classic")");
    reject("author", R"("author":[])");
    reject("hint", R"("hint":null)");
    reject("typo", R"("typo":1)");
    reject("dark", R"("dark":{},"dark":{})");
    reject("dark", R"("dark":null)");
    reject("light.text", R"("light":{"text":0})");
    reject("dark.accent", R"("dark":{"accent":"#000000","accent":"#ffffff"})");
    reject("light.typo", R"("light":{"typo":"#abcdef"})");
    reject("hero", R"("hero":[])");
    reject("hero.ink", R"("hero":{"ink":"#ffffff","ink":"#abcdef"})");
    reject("hero.stops", R"("hero":{"stops":"#000000"})");
    reject("hero.stops", R"("hero":{"stops":["#000000","#ffffff"]})");
    reject("hero.stops", R"("hero":{"stops":["#000000","#ffffff","#ffffff","#ffffff"]})");
    reject("hero.stops[0]", R"("hero":{"stops":[null,"#abcdef",false]})");
    reject("hero.stops[1]", R"("hero":{"stops":["#000000",null,"#ffffff"]})");
    for (const auto* invalid : {"#fff", "ffffff", "#00ff00f", "#0011fg", "#0000000g", "#-10000", "red"}) {
        reject("scrim", std::string{R"("scrim":")"} + invalid + '"');
    }
    for (const auto* invalid : {"", ".", "..", "../file", "dir/file", "dir\\\\image", "/image", "file:a", "https://example.org/a", "builtin:other", "x\\u0000y"}) {
        reject("hero.image", std::string{R"("hero":{"image":")"} + invalid + R"("})");
    }
}
