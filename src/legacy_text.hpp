#pragma once
#include <stdexcept>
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
} // namespace boarder
