#include "menu_art.hpp"
#include <iostream>
#include <stdexcept>

namespace {
boarder::MenuEntrance entrance(const char* first, const char* last, const char* still, const char* seconds) {
    return {{{"first_fade_in_frame", first, {}}, {"last_fade_in_frame", last, {}},
             {"still_frame", still, {}}, {"fade_in_time", seconds, {}}}, 66};
}

void invalid(const char* first, const char* last, const char* still, const char* seconds) {
    try { entrance(first, last, still, seconds); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted an invalid ceremony entrance");
}
} // namespace

int main() try {
    const auto club = entrance("0", "49", "50", "1");
    if (club.frame(.5, false) != 24.5 || club.complete(1) || club.frame(1, false) != 49 ||
        !club.complete(1.01) || club.frame(1.01, false) != 50)
        throw std::logic_error("Lost a fractional pose or skipped the endpoint before the still frame");
    if (club.frame(0, true) != 50 || club.frame(.5, true) != 50)
        throw std::logic_error("Reduced motion still plays the entrance");

    const auto shifted = entrance("5", "20", "65", "2");
    if (shifted.frame(0, false) != 5 || shifted.frame(.5, false) != 8.75 || shifted.frame(3, false) != 65)
        throw std::logic_error("Ignored the template's frame range or duration");
    const auto instant = entrance("5", "20", "65", "0");
    if (!instant.complete(0) || instant.frame(0, false) != 65)
        throw std::logic_error("A zero-length entrance must open on the still frame");

    invalid("-1", "49", "50", "1");
    invalid("0", "49.5", "50", "1");
    invalid("0", "49", "66", "1");
    invalid("10", "9", "50", "1");
    invalid("0", "51", "50", "1");
    invalid("0", "49", "50", "-0.1");
    invalid("0", "49", "50", "nan");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
