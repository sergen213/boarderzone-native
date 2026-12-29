#pragma once

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
inline constexpr std::size_t save_record_limit = 4096;
inline constexpr std::size_t save_byte_limit = 1024 * 1024;
std::string decode_player_text(std::string_view value);
// Lowercase basename within Saved_Data, not a game-relative path.
bool is_save_data(std::string_view filename_key);
enum class SaveLiteralMode { Windows, LegacyNative };
class UnsupportedSaveIndexVersion : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
// Inspects just this file. Player index entries never trigger other file reads.
nlohmann::json inspect_save_data(const std::filesystem::path& file,
                                SaveLiteralMode mode = SaveLiteralMode::Windows);
std::optional<std::string> indexed_player_name(const std::filesystem::path& index, const std::filesystem::path& slot);
} // namespace boarder
