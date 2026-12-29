#pragma once
#include "installation.hpp"
#include "race_messages.hpp"
#include <filesystem>
#include <fstream>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class NetworkTraceWriter {
public:
    NetworkTraceWriter(const fs::path& file, const LobbyState& lobby, std::uint32_t initial_checksum);
    void record(const FieldTick& field, std::uint32_t post_checksum);
    void finish();
private:
    std::ofstream output_;
    unsigned seats_, tick_limit_;
    unsigned ticks_ = 0;
    std::uint8_t disconnected_ = 0;
    std::uint32_t checksum_;
};

struct NetworkTraceTick {
    FieldTick field;
    std::uint32_t checksum;
};

class NetworkTraceReader {
public:
    explicit NetworkTraceReader(const fs::path& file);
    const LobbyState& lobby() const { return lobby_; }
    std::uint32_t initial_checksum() const { return initial_checksum_; }
    // A clean end without RaceDone leaves an unconfirmed, usable prefix.
    std::optional<NetworkTraceTick> next();
    bool confirmed() const { return confirmed_; }
private:
    std::ifstream input_;
    LobbyState lobby_{};
    unsigned ticks_ = 0;
    std::uint8_t disconnected_ = 0;
    std::uint32_t initial_checksum_, checksum_;
    bool ended_ = false, confirmed_ = false;
};

nlohmann::json verify_network_trace(const Installation& game, const fs::path& file);
nlohmann::json compare_network_traces(const fs::path& first, const fs::path& second);
} // namespace boarder
