#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
class Installation;

class AnnouncerRules {
    static constexpr std::string_view default_directory = "data/snd/announcer";
public:
    explicit AnnouncerRules(const Installation& game,
                            std::string_view phrase_file = "data/snd/announcer/lines.txt",
                            std::string_view sample_directory = default_directory);
    explicit AnnouncerRules(std::string_view source);

    // Replace a phrase until its next binding. Each token is a rule name or a quoted .au leaf.
    void bind(std::string_view rule, std::span<const std::string> names);
    static constexpr std::size_t max_clips = 512;
    // Expand a rule or quoted leaf to game-relative sample keys in playback order.
    std::vector<std::string> expand(std::string_view rule, std::uint32_t& seed) const;
private:
    struct Token {
        std::string value;
        bool sample;
    };
    struct Alternative {
        int cumulative_weight;
        std::vector<Token> tokens;
    };
    std::string directory_;
    std::map<std::string, std::vector<Alternative>, std::less<>> rules_;
    void parse(std::string_view source);
};
} // namespace boarder
