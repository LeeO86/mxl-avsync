#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace avsync {

// RFC 4122 UUID version 5 (SHA-1), URL namespace 6ba7b811-9dad-11d1-80b4-00c04fd430c8.
std::string uuid_v5(std::string_view name);
std::string uuid_v5(std::string_view namespace_uuid, std::string_view name);
// UUIDs are compared in lower case: the same id may be written in capitals.
inline std::string lower_case(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

inline bool uuid_ok(const std::string& text)
{
    if (text.size() != 36) {
        return false;
    }
    for (size_t i = 0; i < text.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? text[i] != '-' : std::string("0123456789abcdefABCDEF").find(text[i]) == std::string::npos) {
            return false;
        }
    }
    return true;
}

std::string websocket_accept(std::string_view client_key);

} // namespace avsync
