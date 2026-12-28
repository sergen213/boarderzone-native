#pragma once

namespace boarder {
// Grandma Get_Literal (100017b0): consume at most two bytes after the
// escape selector. The first non-digit stays available to the caller.
char grandma_escaped_byte(char selector, auto peek, auto consume) {
    const bool hex = selector == 'x';
    if (hex || (selector >= '0' && selector <= '7')) {
        const int base = hex ? 16 : 8;
        int value = hex ? 0 : selector - '0';
        for (int i = 0; i < 2; ++i) {
            const int byte = peek();
            const int digit = byte >= '0' && byte <= '9' ? byte - '0'
                            : byte >= 'A' && byte <= 'F' ? byte - 'A' + 10
                            : byte >= 'a' && byte <= 'f' ? byte - 'a' + 10 : base;
            if (digit >= base) break;
            consume();
            value = value * base + digit;
        }
        return static_cast<char>(static_cast<unsigned char>(value));
    }
    switch (selector) {
    case 'a': return '\a';
    case 'b': return '\b';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'v': return '\v';
    default: return selector; // Quotes, backslash and unknown escapes.
    }
}
} // namespace boarder
