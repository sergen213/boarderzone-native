#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace boarder::recovery {
std::uint64_t checksum(std::string_view bytes);
void put_number(std::string& out, std::uint64_t value);
void put_text(std::string& out, std::string_view text);
void check_recovery(bool ok);
std::uint64_t take_number(std::string_view& bytes);
std::string_view take_text(std::string_view& bytes);
} // namespace boarder::recovery
