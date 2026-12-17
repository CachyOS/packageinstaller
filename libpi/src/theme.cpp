// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/theme.hpp"
#include "pi/json.hpp"
#include "pi/string_utils.hpp"

#include <algorithm>
#include <locale>
#include <ranges>
#include <utility>

#include <boost/pfr/core_name.hpp>

namespace {

using pi::theme::Hero;
namespace utils = pi::utils;
using rapidjson::Value;
using namespace std::string_view_literals;

constexpr auto kRgb                  = "#RRGGBB"sv;
constexpr auto kArgb                 = "#AARRGGBB"sv;
constexpr std::uint32_t kOpaqueAlpha = 0xff000000U;
constexpr std::array kBuiltinIcons{"cachyos-pi"sv, "cachyos-logo"sv};
constexpr std::array kOptionalFields{"extends"sv, "hint"sv, "author"sv};

bool valid_image(const Hero& hero) {
    const auto& name = hero.image;
    return !hero.builtin_icon().empty() || (!utils::trim(name).empty() && name != "." && name != ".." && name.find_first_of(":/\\") == std::string_view::npos);
}

struct Reader {
    bool partial{};
    std::string error;

    // Consume each known field once. Leftovers are unknown or duplicated.
    bool field(Value& object, std::string_view key, auto& out) {
        if (!error.empty()) {
            return false;
        }
        const auto it = std::ranges::find(object.MemberBegin(), object.MemberEnd(), key, pi::json::member_name);
        if (it != object.MemberEnd()) {
            read(it->value, key, out);
            object.RemoveMember(it);
            return error.empty();
        }
        if (key == "name" || (!partial && !std::ranges::contains(kOptionalFields, key))) {
            error = fmt::format("{} is required", key);
        }
        return false;
    }

    void fields(Value& object, auto& target) {
        boost::pfr::for_each_field_with_name(target, [&](std::string_view name, auto& out) { field(object, name, out); });
        if (error.empty() && !object.ObjectEmpty()) {
            error = fmt::format("{} is unknown or duplicated", pi::json::member_name(*object.MemberBegin()));
        }
    }

    void fields(Value& object, Hero& hero) {
        field(object, "stops", hero.stops);
        if (field(object, "image", hero.image)) {
            hero.imageVendor.clear();
            if (!valid_image(hero)) {
                error = "image requires a built-in image, none or a local filename";
            }
        }
        fields<pi::theme::HeroColors<std::uint32_t>>(object, hero);
    }

    void read(Value& value, std::string_view key, std::string& out) {
        const auto str = pi::json::string(value);
        if (!str || std::ranges::any_of(*str, [](char c) { return std::iscntrl(c, std::locale::classic()); })) {
            error = fmt::format("{} requires a text string without control characters", key);
        } else if (key == "name" && utils::trim(*str).empty()) {
            error = "name must not be empty";
        } else {
            out = *str;
        }
    }

    void read(Value& value, std::string_view key, std::uint32_t& out) {
        const auto text = pi::json::string(value).value_or(""sv);
        const auto rgb  = utils::strip_prefix(text, "#"sv).and_then(utils::parse_uint_exact<std::uint32_t, utils::IntegerBase::Hex>);
        if (rgb && (text.size() == kRgb.size() || text.size() == kArgb.size())) {
            out = text.size() == kRgb.size() ? *rgb | kOpaqueAlpha : *rgb;
        } else if (error.empty()) {
            error = fmt::format("{} requires {} or {}", key, kRgb, kArgb);
        }
    }

    void read(Value& value, std::string_view key, decltype(Hero::stops)& stops) {
        if (!value.IsArray() || value.Size() != stops.size()) {
            error = fmt::format("{} requires exactly {} colours", key, stops.size());
            return;
        }
        for (auto [index, pair] : std::ranges::views::zip(value.GetArray(), stops) | std::ranges::views::enumerate) {
            auto [input, output] = pair;
            read(input, fmt::format("{}[{}]", key, index), output);
        }
    }

    void read(Value& object, std::string_view key, auto& target) {
        if (!object.IsObject()) {
            error = fmt::format("{} requires an object", key);
            return;
        }
        fields(object, target);
        if (!error.empty()) {
            error = fmt::format("{}.{}", key, error);
        }
    }
};

}  // namespace

auto pi::theme::Hero::builtin_icon() const noexcept -> std::string_view {
    const auto icon = utils::strip_prefix(image, "builtin:").value_or("");
    return std::ranges::contains(kBuiltinIcons, icon) ? icon : std::string_view{};
}

auto pi::theme::parse(std::string_view json, std::span<const Vendor> vendors) -> Result<Theme> {
    auto root = pi::json::parse(json);
    if (!root || !root->IsObject()) {
        return make_error(ErrorCode::ParseError, "expected a JSON theme object");
    }
    Theme result;
    Reader reader;
    std::string parent;
    if (reader.field(*root, "extends", parent)) {
        const auto vendor = std::ranges::find(vendors, parent, &Vendor::id);
        if (vendor == vendors.end()) {
            return make_error(ErrorCode::ParseError, "extends must name an existing vendor theme");
        }
        reader.partial = true;
        result         = vendor->theme;
        result.hint.clear();
        result.author.clear();
        result.hero.imageVendor = std::move(parent);
    }
    reader.fields(*root, result);
    return reader.error.empty() ? Result<Theme>{std::move(result)} : make_error(ErrorCode::ParseError, std::move(reader.error));
}
