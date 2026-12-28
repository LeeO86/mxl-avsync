#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace avsync {

// For JSON from outside. nlohmann copies and dumps a value recursively, so a very deep one overflows
// the stack: more than 64 open brackets are refused before the parse, like any other parse error.
inline nlohmann::json parse_json(const std::string& text, bool allow_exceptions = true)
{
    int depth = 0;
    bool in_string = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') ++i;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == ']' || c == '}') {
            --depth;
        } else if ((c == '[' || c == '{') && ++depth > 64) {
            if (allow_exceptions) {
                throw nlohmann::json::parse_error::create(101, i, "more than 64 open brackets", static_cast<const nlohmann::json*>(nullptr));
            }
            return nlohmann::json(nlohmann::json::value_t::discarded);
        }
    }
    return nlohmann::json::parse(text, nullptr, allow_exceptions);
}

} // namespace avsync
