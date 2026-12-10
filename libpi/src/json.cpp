// Copyright (C) 2026 Vladislav Nepogodin
//
// This file is part of CachyOS GUCC.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
#include "pi/json.hpp"
#include "pi/string_utils.hpp"

#include <utility>  // for move

#include <rapidjson/memorystream.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/reader.h>
#include <rapidjson/stringbuffer.h>

namespace {

// NOLINTBEGIN(bugprone-derived-method-shadowing-base-method): SAX handlers use static dispatch.
class BoundedDocument final : public rapidjson::Document {
 public:
    bool StartObject() { return ++m_depth <= pi::json::kMaxDepth && rapidjson::Document::StartObject(); }
    bool StartArray() { return ++m_depth <= pi::json::kMaxDepth && rapidjson::Document::StartArray(); }
    bool EndObject(rapidjson::SizeType size) {
        --m_depth;
        return rapidjson::Document::EndObject(size);
    }
    bool EndArray(rapidjson::SizeType size) {
        --m_depth;
        return rapidjson::Document::EndArray(size);
    }

 private:
    std::size_t m_depth{};
};
// NOLINTEND(bugprone-derived-method-shadowing-base-method)

}  // namespace

namespace pi::json {

auto parse(std::string_view text) noexcept -> std::optional<rapidjson::Document> {
    constexpr unsigned flags = static_cast<unsigned>(rapidjson::kParseValidateEncodingFlag)
        | rapidjson::kParseIterativeFlag | rapidjson::kParseFullPrecisionFlag;

    text = utils::strip_prefix(text, "\xef\xbb\xbf").value_or(text);
    rapidjson::MemoryStream input{text.data(), text.size()};

    rapidjson::Reader reader;
    BoundedDocument document;
    const auto events = [&](rapidjson::Document&) { return reader.Parse<flags>(input, document); };
    document.Populate(events);

    // RapidJSON also signals end of input at a literal NUL.
    if (reader.HasParseError() || input.Tell() != text.size()) {
        return std::nullopt;
    }
    return rapidjson::Document{std::move(document)};
}

auto to_string(const rapidjson::Value& value) -> std::string {
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer{buffer};
    value.Accept(writer);
    buffer.Put('\n');
    return {buffer.GetString(), buffer.GetSize()};
}

}  // namespace pi::json
