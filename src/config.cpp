#include "config.hpp"

#include <fstream>
#include <stdexcept>
#include <string_view>

namespace boarder {
namespace {
class Reader {
    const std::filesystem::path& path_;
    std::string_view source_;
    std::size_t cursor_ = 0;
    std::size_t entries_ = 0;

    [[noreturn]] void fail(const char* reason) const {
        throw std::runtime_error(path_.string() + " at byte " + std::to_string(cursor_) + ": " + reason);
    }
    char peek() const { return cursor_ < source_.size() ? source_[cursor_] : '\0'; }
    bool consume(char expected) {
        if (peek() != expected) return false;
        ++cursor_;
        return true;
    }
    void skip_space() {
        for (;;) {
            const auto start = source_.find_first_not_of(" \t\r\n", cursor_);
            cursor_ = std::min(start, source_.size());
            if (!source_.substr(cursor_).starts_with("//")) return;
            cursor_ = std::min(source_.find('\n', cursor_), source_.size());
        }
    }
    void assignment(Setting& entry) {
        skip_space();
        const auto start = cursor_;
        entry.begin = start;
        unsigned nesting = 0;
        while (peek()) {
            if (consume('"')) {
                const auto closing = source_.find('"', cursor_);
                if (closing == source_.npos) fail("missing closing quote");
                cursor_ = closing + 1;
                continue;
            }
            if (peek() == ';') break;
            if (peek() == '{') ++nesting;
            if (peek() == '}') {
                if (!nesting) break;
                --nesting;
            }
            if (peek() == '=') fail("missing semicolon");
            ++cursor_;
        }
        auto value = source_.substr(start, cursor_ - start);
        value = value.substr(0, value.find_last_not_of(" \t\r\n") + 1);
        if (nesting != 0 || value.empty()) fail("malformed assignment");
        if (!consume(';') && peek() != '\0') fail("expected semicolon");
        entry.value = value;
        entry.end = start + value.size();
    }
public:
    Reader(const std::filesystem::path& path, std::string_view source) : path_(path), source_(source) {}

    std::vector<Setting> block(unsigned depth = 0, Setting* parent = nullptr) {
        if (depth > 32) fail("excessive nesting");
        std::vector<Setting> result;
        for (;;) {
            skip_space();
            if (parent && consume('}')) {
                parent->end = cursor_;
                skip_space();
                if (consume(';')) parent->end = cursor_;
                return result;
            }
            if (cursor_ == source_.size() && !depth) return result;
            const auto end = source_.find_first_of("{}=;\r\n\t \"", cursor_);
            // Stock skyscraper materials include an unnamed block. Preserve it
            // without making it visible to lookups for the "material" class.
            if (end == source_.npos || (end == cursor_ && peek() != '{')) fail("expected setting or block name");
            if (++entries_ > 250000) fail("too many settings");
            auto& entry = result.emplace_back();
            entry.begin = cursor_;
            entry.name = source_.substr(cursor_, end - cursor_);
            cursor_ = end;
            skip_space();
            if (consume('{')) entry.children = block(depth + 1, &entry);
            else if (consume('=')) assignment(entry);
            else fail("expected assignment or block");
        }
    }
};
} // namespace

std::vector<Setting> parse_settings(const std::filesystem::path& file, std::string_view source) {
    if (source.size() > 16 * 1024 * 1024) throw std::runtime_error("Config too large: " + file.string());
    if (source.contains('\0')) throw std::runtime_error("Cannot read text config: " + file.string());
    return Reader(file, source).block();
}

std::vector<Setting> read_settings(const std::filesystem::path& file) {
    const auto length = std::filesystem::file_size(file);
    if (length > 16 * 1024 * 1024) throw std::runtime_error("Config too large: " + file.string());
    std::string text(length, '\0');
    std::ifstream input(file, std::ios::binary);
    if (!input.read(text.data(), length))
        throw std::runtime_error("Cannot read text config: " + file.string());
    return parse_settings(file, text);
}
} // namespace boarder
