#pragma once

#include <cstddef>
#include <string_view>

namespace SharedText
{
    // Shared memory is untrusted; a fixed-size field need not contain a terminator.
    template<std::size_t N>
    constexpr std::string_view View(const char (&text)[N]) noexcept
    {
        std::size_t length = 0;
        while (length < N && text[length] != '\0')
            ++length;
        return {text, length};
    }
} // namespace SharedText
