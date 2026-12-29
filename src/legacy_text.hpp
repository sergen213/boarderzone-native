#pragma once
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>

namespace boarder {
// Consume one UTF-8 code point from nonempty text. Only C2 and C3 can
// start a multibyte sequence representing one Latin-1 byte.
inline unsigned char take_latin1_byte(std::string_view& text) {
    const unsigned char lead = text.front();
    if (lead < 128) {
        text.remove_prefix(1);
        return lead;
    }
    if ((lead != 0xc2 && lead != 0xc3) || text.size() < 2 || (text[1] & 0xc0) != 0x80)
        throw std::runtime_error("Expected UTF-8 text representable in Latin-1");
    const unsigned char byte = static_cast<unsigned char>(((lead & 3) << 6) | (text[1] & 63));
    text.remove_prefix(2);
    return byte;
}

// The same float stream overload writes CPU ratings, trick grades and
// split times (B 44e5df / 43dac4 / 45e27a; E 44e5cf / 43dab4 / 45e158).
inline void append_windows_float(std::string& out, float value) {
    // Windows rounds decimal halfway cases away from zero. Widen exactly,
    // then break ties by one double step, not a full step of the saved float.
    const double wide = value;
    char buffer[32];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, std::nextafter(wide, wide * 2),
                                            std::chars_format::general, 6);
    if (error != std::errc{}) throw std::runtime_error("Cannot encode Windows number");
    out.append(buffer, end);
    // The original stream always prints three exponent digits.
    if (end - buffer >= 4 && end[-4] == 'e') out.insert(out.size() - 2, 1, '0');
}
} // namespace boarder
