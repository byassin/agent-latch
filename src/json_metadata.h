#pragma once

#include <cctype>
#include <string_view>

// Only direct object members may supply identity and state, never nested tool inputs.
namespace agent_latch::metadata {

inline void SkipJsonSpace(std::string_view json, std::size_t* offset) {
    while (*offset < json.size() && std::isspace(static_cast<unsigned char>(json[*offset]))) { ++*offset; }
}

inline bool SkipJsonValue(std::string_view json, std::size_t* offset, unsigned int depth = 0) {
    SkipJsonSpace(json, offset);
    if (*offset >= json.size() || depth > 64) { return false; }
    const char first = json[(*offset)++];
    if (first == '"') {
        while (*offset < json.size()) {
            const char ch = json[(*offset)++];
            if (ch == '"') { return true; }
            if (static_cast<unsigned char>(ch) < 32) { return false; }
            if (ch == '\\') {
                if (*offset >= json.size()) { return false; }
                ++*offset;
            }
        }
        return false;
    }
    if (first == '{' || first == '[') {
        const char end = first == '{' ? '}' : ']';
        SkipJsonSpace(json, offset);
        if (*offset < json.size() && json[*offset] == end) { ++*offset; return true; }
        for (;;) {
            if (first == '{') {
                SkipJsonSpace(json, offset);
                if (*offset >= json.size() || json[*offset] != '"' || !SkipJsonValue(json, offset, depth + 1)) { return false; }
                SkipJsonSpace(json, offset);
                if (*offset >= json.size() || json[(*offset)++] != ':') { return false; }
            }
            if (!SkipJsonValue(json, offset, depth + 1)) { return false; }
            SkipJsonSpace(json, offset);
            if (*offset >= json.size()) { return false; }
            const char next = json[(*offset)++];
            if (next == end) { return true; }
            if (next != ',') { return false; }
        }
    }
    const std::size_t start = *offset - 1;
    while (*offset < json.size() && json[*offset] != ',' && json[*offset] != ']' && json[*offset] != '}' &&
           !std::isspace(static_cast<unsigned char>(json[*offset]))) { ++*offset; }
    const auto token = json.substr(start, *offset - start);
    return token == "true" || token == "false" || token == "null" ||
        (!token.empty() && (token.front() == '-' || std::isdigit(static_cast<unsigned char>(token.front()))));
}

// Inspect direct metadata members, not strings or nested tool-input objects.
// Return the value's start without requiring its whole value to fit in a read
// block: lifecycle payloads may contain a large final message after their type.
inline std::string_view DirectJsonValue(std::string_view json, std::string_view field) {
    std::size_t offset = 0;
    SkipJsonSpace(json, &offset);
    if (offset >= json.size() || json[offset++] != '{') { return {}; }
    for (;;) {
        SkipJsonSpace(json, &offset);
        const std::size_t key_start = offset;
        if (offset >= json.size() || json[offset] != '"' || !SkipJsonValue(json, &offset)) { return {}; }
        const auto key = json.substr(key_start, offset - key_start);
        SkipJsonSpace(json, &offset);
        if (offset >= json.size() || json[offset++] != ':') { return {}; }
        SkipJsonSpace(json, &offset);
        if (key.size() == field.size() + 2 && key.substr(1, field.size()) == field) {
            return json.substr(offset);
        }
        if (!SkipJsonValue(json, &offset)) { return {}; }
        SkipJsonSpace(json, &offset);
        if (offset >= json.size() || json[offset++] != ',') { return {}; }
    }
}

inline std::string_view DirectJsonString(std::string_view json, std::string_view field) {
    const auto value = DirectJsonValue(json, field);
    std::size_t length = 0;
    if (value.empty() || value.front() != '"' || !SkipJsonValue(value, &length)) { return {}; }
    return value.substr(1, length - 2);
}

inline std::string_view Field(std::string_view json, std::string_view name) {
    const auto value = DirectJsonValue(json, name);
    std::size_t length = 0;
    if (!SkipJsonValue(value, &length)) { return {}; }
    return value.substr(0, length);
}

}  // namespace agent_latch::metadata
