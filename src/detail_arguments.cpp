#include "detail_arguments.hpp"

#include <stdexcept>

namespace boarder {
namespace {
template<class T> struct Choice {
    std::string_view name;
    T value;
};

constexpr Choice<GameDetail> presets[] = {
    {"installed", GameDetail::installed}, {"low", GameDetail::low}, {"standard", GameDetail::standard},
    {"high", GameDetail::high}, {"very-high", GameDetail::very_high}, {"custom", GameDetail::custom},
};
constexpr Choice<TextureResolution> resolutions[] = {
    {"very-low", TextureResolution::very_low}, {"low", TextureResolution::low},
    {"medium", TextureResolution::medium}, {"high", TextureResolution::high},
};
constexpr Choice<TextureDepth> depths[] = {
    {"8", TextureDepth::indexed}, {"16", TextureDepth::high_color},
    {"24", TextureDepth::true_color}, {"compressed", TextureDepth::compressed},
};
constexpr Choice<bool> switches[] = {{"on", true}, {"off", false}};
constexpr Choice<std::optional<bool> OriginalGraphics::*> flags[] = {
    {"player-shadow", &OriginalGraphics::player_shadow},
    {"player-trail", &OriginalGraphics::player_trail},
    {"player-lit", &OriginalGraphics::player_lit},
    {"volumetric-shadows", &OriginalGraphics::volumetric_shadows},
    {"snowflakes-lit", &OriginalGraphics::snowflakes_lit},
};

template<class T, std::size_t N>
std::string_view name_of(T value, const Choice<T> (&choices)[N]) {
    for (const auto& choice : choices)
        if (choice.value == value) return choice.name;
    throw std::runtime_error("Invalid graphics detail selection");
}

template<class T, std::size_t N>
T parse_choice(std::string_view key, std::string_view text, const Choice<T> (&choices)[N]) {
    for (const auto& choice : choices)
        if (choice.name == text) return choice.value;
    throw std::runtime_error("Invalid graphics detail " + std::string(key) + ": " + std::string(text));
}

void parse_override(OriginalGraphics& graphics, std::string_view item) {
    const auto separator = item.find('=');
    if (separator == std::string_view::npos)
        throw std::runtime_error("Expected graphics detail key=value: " + std::string(item));
    const auto key = item.substr(0, separator);
    const auto value = item.substr(separator + 1);
    const auto assign = [&](auto& field, const auto& choices) {
        if (field.has_value()) throw std::runtime_error("Duplicate graphics detail: " + std::string(key));
        field = parse_choice(key, value, choices);
    };
    if (key == "base") {
        assign(graphics.custom_base, presets);
        if (graphics.custom_base == GameDetail::installed || graphics.custom_base == GameDetail::custom)
            throw std::runtime_error("Graphics detail base must be a named preset");
        return;
    }
    if (key == "resolution") return assign(graphics.resolution, resolutions);
    if (key == "depth") return assign(graphics.depth, depths);
    for (const auto& flag : flags)
        if (key == flag.name) return assign(graphics.*flag.value, switches);
    throw std::runtime_error("Unknown graphics detail: " + std::string(key));
}
} // namespace

std::string detail_argument(const OriginalGraphics& graphics) {
    std::string result(name_of(graphics.preset, presets));
    if (graphics.preset != GameDetail::custom) return result;
    const auto append = [&](std::string_view key, const auto& field, const auto& choices) {
        if (!field.has_value()) return;
        result += ',';
        result += key;
        result += '=';
        result += name_of(*field, choices);
    };
    append("base", graphics.custom_base, presets);
    append("resolution", graphics.resolution, resolutions);
    append("depth", graphics.depth, depths);
    for (const auto& flag : flags) append(flag.name, graphics.*flag.value, switches);
    return result;
}

OriginalGraphics parse_detail_argument(std::string_view argument) {
    OriginalGraphics graphics;
    auto comma = argument.find(',');
    graphics.preset = parse_choice("preset", argument.substr(0, comma), presets);
    if (comma != std::string_view::npos && graphics.preset != GameDetail::custom)
        throw std::runtime_error("Graphics detail base and overrides require custom");
    while (comma != std::string_view::npos) {
        argument.remove_prefix(comma + 1);
        comma = argument.find(',');
        parse_override(graphics, argument.substr(0, comma));
    }
    return graphics;
}
} // namespace boarder
