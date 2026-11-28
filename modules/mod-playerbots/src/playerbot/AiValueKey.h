#pragma once
// AI_VALUE_LOOKUP_20261113: builds the qualified value key "name::param"
// used by AiObjectContext::GetValue/HasValue. Byte for byte the same string as
// the old std::string(name) + "::" + param, and for an int32 param the same
// digits as the old std::ostringstream << int32 (classic locale: optional
// '-' followed by decimal digits, no grouping, no '+'). Only the number of
// allocations changes: one (or none within the SSO buffer) instead of up to
// three, plus no stream object. Pure; covered by tests/AiValueLookupTest.cpp.

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace ai
{
namespace value_key
{
    inline std::string Qualified(std::string_view name, std::string_view param)
    {
        std::string key;
        key.reserve(name.size() + 2 + param.size());
        key.append(name.data(), name.size());
        key.append("::", 2);
        key.append(param.data(), param.size());
        return key;
    }

    inline std::string Qualified(std::string_view name, std::int32_t param)
    {
        char digits[16]; // "-2147483648" is 11 characters
        std::to_chars_result const r = std::to_chars(digits, digits + sizeof(digits), param);
        return Qualified(name, std::string_view(digits, std::size_t(r.ptr - digits)));
    }
}
}
