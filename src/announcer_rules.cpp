#include "announcer_rules.hpp"
#include "career.hpp"
#include "installation.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
constexpr std::size_t max_source = 1024 * 1024;

std::string data_path(std::string_view path) {
    if (path.size() > 1024) throw std::runtime_error("Announcer path too long");
    auto key = resource_key(path);
    if (!key.starts_with("data/")) throw std::runtime_error("Announcer path outside Data: " + key);
    return key;
}

std::string sample_key(std::string_view leaf) {
    auto key = resource_key(leaf);
    if (key.contains('/') || !key.ends_with(".au") || key.size() == 3)
        throw std::runtime_error("Expected an announcer .au filename: " + key);
    return key;
}

std::string_view next_token(std::string_view& line) {
    const auto start = line.find_first_not_of(" \t");
    if (start == line.npos) return {};
    line.remove_prefix(start);
    auto size = line.find_first_of(" \t{};\"");
    if (line.front() == '"') {
        const auto end = line.find('"', 1);
        if (end == line.npos) throw std::runtime_error("Unclosed announcer sample quote");
        size = end + 1;
    } else if (size == 0) {
        size = 1;
    }
    const auto token = line.substr(0, size);
    if (token.size() > 255) throw std::runtime_error("Announcer token too long");
    line.remove_prefix(token.size());
    return token;
}
} // namespace

AnnouncerRules::AnnouncerRules(const Installation& game, std::string_view phrase_file,
                               std::string_view sample_directory) {
    if (sample_directory.ends_with('/') || sample_directory.ends_with('\\')) sample_directory.remove_suffix(1);
    directory_ = data_path(sample_directory) + '/';
    const auto& path = game.require(data_path(phrase_file));
    const auto length = fs::file_size(path);
    if (length > max_source) throw std::runtime_error("Announcer configuration too large: " + path.string());
    std::string source(length, '\0');
    std::ifstream input(path, std::ios::binary);
    if (!input.read(source.data(), length)) throw std::runtime_error("Cannot read announcer rules: " + path.string());
    parse(source);
}

AnnouncerRules::AnnouncerRules(std::string_view source) : directory_(default_directory) {
    directory_ += '/';
    parse(source);
}

void AnnouncerRules::parse(std::string_view source) {
    if (source.size() > max_source || source.contains('\0')) throw std::runtime_error("Invalid announcer configuration");
    std::string_view name;
    std::vector<Alternative>* rule = nullptr;
    // G 1010b620: strip // comments, then take one choice per nonblank line inside a segment.
    while (!source.empty()) {
        auto line = source.substr(0, source.find_first_of("\r\n"));
        source.remove_prefix(line.size());
        if (!source.empty()) source.remove_prefix(1);
        line = line.substr(0, line.find("//"));
        Alternative* choice = nullptr;
        for (;;) {
            const auto token = next_token(line);
            if (token.empty()) break;
            if (token == "}") {
                // Both retail files have an unmatched }; after dirty_act.
                if (!name.empty()) throw std::runtime_error("Missing announcer rule body");
                rule = nullptr;
                choice = nullptr;
            } else if (token == "{") {
                if (name.empty()) throw std::runtime_error("Missing announcer rule name");
                // G 1010bd7d..1010bdcc assigns both the choices and their total
                // to the returned map entry, even when the name already exists.
                rule = &rules_[std::string(name)];
                rule->clear();
                name = {};
            } else if (token == ";") {
                if (rule || !name.empty()) throw std::runtime_error("Unexpected semicolon in announcer rule");
            } else if (!rule) {
                if (!name.empty() || token.front() == '"') throw std::runtime_error("Invalid announcer rule name");
                name = token;
            } else {
                if (!choice) {
                    // G 1010bc33: isdigit(first byte), then atoi. Numeric rule names
                    // elsewhere (notably 180..1440 in TRICK_NAME) are not weights.
                    const bool weighted = token.front() >= '0' && token.front() <= '9';
                    int weight = 1;
                    if (weighted && std::from_chars(token.data(), token.data() + token.size(), weight).ec != std::errc{})
                        throw std::runtime_error("Announcer weight out of range");
                    const int previous = rule->empty() ? 0 : rule->back().cumulative_weight;
                    if (weight > std::numeric_limits<int>::max() - previous)
                        throw std::runtime_error("Announcer weight sum out of range");
                    choice = &rule->emplace_back(previous + weight, std::vector<Token>{});
                    if (weighted) continue; // A weight alone is a deliberate silence.
                }
                if (token.front() == '"') choice->tokens.push_back({sample_key(token.substr(1, token.size() - 2)), true});
                else choice->tokens.push_back({std::string(token), false});
            }
        }
    }
    if (rule || !name.empty()) throw std::runtime_error("Incomplete announcer rule");

    // G 1010be27..1010bed0 checks the final definitions, allowing forward
    // references. Unknown names supplied later by the rider are different.
    for (const auto& [phrase, choices] : rules_) {
        for (const auto& alternative : choices) {
            for (const auto& token : alternative.tokens) {
                if (!token.sample && !rules_.contains(token.value))
                    throw std::runtime_error("Unknown announcer rule " + token.value + " in " + phrase);
            }
        }
    }
}

void AnnouncerRules::bind(std::string_view rule, std::span<const std::string> names) {
    // G US 1010c5e5..1010c623 / EU 1010c545..1010c583 replaces the
    // definition with one weight-1 alternative, not just for the next call.
    const auto found = rules_.find(rule);
    if (found == rules_.end()) return;
    auto& options = found->second;
    options.resize(1);
    auto& choice = options.front();
    choice.cumulative_weight = 1;
    choice.tokens.resize(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        choice.tokens[i].value = names[i];
        choice.tokens[i].sample = false;
    }
}

std::vector<std::string> AnnouncerRules::expand(std::string_view rule, std::uint32_t& seed) const {
    std::vector<std::string> result;
    // A single request may fill the entire queue. Even when it overflows,
    // finish the bounded traversal: later named words still consume draws.
    bool overflow = false;
    auto append = [&](const std::string& key) {
        if (result.size() == max_clips) overflow = true;
        else result.push_back(directory_ + key);
    };
    constexpr unsigned max_visits = 4096;
    unsigned visits = 0;
    auto visit = [&](auto& self, std::string_view name, unsigned depth) -> bool {
        if (depth >= 64 || ++visits > max_visits) return false;
        // G US 1010c71c / EU 1010c67c tests for a literal before looking
        // up any token, including the ones copied into a runtime binding.
        if (name.starts_with('"')) {
            if (name.size() > 255 || name.find_first_of("\"\r\n", 1) != name.size() - 1) return true;
            try {
                append(sample_key(name.substr(1, name.size() - 2)));
                return true;
            } catch (const std::runtime_error&) {
                return true; // Skip unsafe substitutions like other unknown runtime tokens.
            }
        }
        const auto found = rules_.find(name);
        if (found == rules_.end()) return true; // G 1010c80e logs and skips an unknown phrase.
        // Even a deterministic rule advances MSVCRT rand; sample leaves do not.
        const auto& options = found->second;
        if (options.empty() || !options.back().cumulative_weight) return true;
        // G 1010c87c..1010c8c1: rand() % sum, then recurse in token order.
        const int roll = career_random(seed) % options.back().cumulative_weight;
        const auto choice = std::ranges::upper_bound(options, roll, {}, &Alternative::cumulative_weight);
        for (const auto& token : choice->tokens) {
            if (token.sample) {
                if (++visits > max_visits) return false;
                append(token.value);
            } else if (!self(self, token.value, depth + 1)) return false;
        }
        return true;
    };
    if (!visit(visit, rule, 0) || overflow) result.clear(); // Never queue part of a runaway expansion.
    return result;
}
} // namespace boarder
