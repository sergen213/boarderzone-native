#include "network_trace.hpp"
#include <array>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr std::string_view magic = "BZRACE1\n";

void require(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}

void check_field(const FieldTick& field, unsigned ticks, unsigned limit, std::size_t seats,
                 std::uint8_t disconnected) {
    require(field.tick == ticks && ticks < limit, "Network trace field tick out of sequence");
    const unsigned lane_mask = (1u << seats) - 1;
    require(!(field.disconnected & (1u | ~lane_mask)) &&
            (field.disconnected & disconnected) == disconnected, "Invalid network trace disconnect mask");
    for (auto seat = seats; seat < field.inputs.size(); ++seat)
        require(field.inputs[seat] == RiderInput{}, "Non-neutral network trace input for an empty seat");
}

void write_frame(std::ostream& output, std::string_view payload) {
    const char size[] = {static_cast<char>(payload.size() >> 8), static_cast<char>(payload.size())};
    output.write(size, sizeof(size));
    output.write(payload.data(), payload.size());
}

std::optional<RaceMessage> read_frame(std::istream& input) {
    std::array<unsigned char, 2> prefix;
    if (!input.read(reinterpret_cast<char*>(prefix.data()), prefix.size())) {
        if (input.gcount() == 0 && input.eof() && !input.bad()) return {};
        throw std::runtime_error("Truncated network trace frame length");
    }
    const auto size = (unsigned(prefix[0]) << 8) | prefix[1];
    require(size > 0 && size <= race_message_limit, "Invalid network trace frame length");
    std::array<char, race_message_limit> payload;
    require(bool(input.read(payload.data(), size)), "Truncated network trace frame payload");
    return decode_message({payload.data(), size});
}

template<class Message>
Message expect_frame(std::istream& input, const char* reason) {
    auto frame = read_frame(input);
    if (frame)
        if (auto* message = std::get_if<Message>(&*frame)) return std::move(*message);
    throw std::runtime_error(reason);
}
} // namespace

NetworkTraceWriter::NetworkTraceWriter(const fs::path& file, const LobbyState& lobby,
                                       std::uint32_t initial_checksum)
    : seats_(lobby.seats.size()), tick_limit_(lobby.rules.ticks), checksum_(initial_checksum) {
    require(lobby.seats.size() >= 2, "Network trace requires at least two seats");
    const auto header = encode_message(lobby);
    const auto loaded = encode_message(RaceLoaded{initial_checksum});
    output_.open(file, std::ios::binary | std::ios::noreplace);
    if (!output_) throw std::runtime_error("Cannot create new network trace: " + file.string());
    output_.write(magic.data(), magic.size());
    write_frame(output_, header);
    write_frame(output_, loaded);
    require(bool(output_.flush()), "Failed writing network trace header");
}

void NetworkTraceWriter::record(const FieldTick& field, std::uint32_t post_checksum) {
    require(output_.is_open(), "Network trace already finished");
    check_field(field, ticks_, tick_limit_, seats_, disconnected_);
    const auto encoded_field = encode_message(field);
    const auto encoded_check = encode_message(StateCheck{ticks_ + 1, post_checksum});
    write_frame(output_, encoded_field);
    write_frame(output_, encoded_check);
    require(bool(output_.flush()), "Failed writing network trace tick");
    ++ticks_;
    disconnected_ = field.disconnected;
    checksum_ = post_checksum;
}

void NetworkTraceWriter::finish() {
    require(output_.is_open(), "Network trace already finished");
    require(ticks_ != 0, "Cannot confirm a zero-tick network trace");
    write_frame(output_, encode_message(RaceDone{ticks_, checksum_}));
    output_.close();
    require(bool(output_), "Failed writing network trace result");
}

NetworkTraceReader::NetworkTraceReader(const fs::path& file) : input_(file, std::ios::binary) {
    if (!input_) throw std::runtime_error("Cannot open network trace: " + file.string());
    std::array<char, magic.size()> header;
    require(bool(input_.read(header.data(), header.size())) &&
            std::string_view(header.data(), header.size()) == magic, "Invalid network trace header");
    lobby_ = expect_frame<LobbyState>(input_, "Network trace expected LobbyState");
    require(lobby_.seats.size() >= 2, "Network trace requires at least two seats");
    initial_checksum_ = checksum_ = expect_frame<RaceLoaded>(input_, "Network trace expected RaceLoaded").checksum;
}

std::optional<NetworkTraceTick> NetworkTraceReader::next() {
    if (ended_) return {};
    auto frame = read_frame(input_);
    if (!frame) {
        ended_ = true;
        return {};
    }
    if (const auto* done = std::get_if<RaceDone>(&*frame)) {
        require(ticks_ != 0 && done->tick == ticks_ && done->checksum == checksum_, "Invalid network trace result");
        require(input_.peek() == std::istream::traits_type::eof(), "Trailing data after network trace result");
        require(input_.eof() && !input_.bad(), "Failed reading network trace end");
        confirmed_ = ended_ = true;
        return {};
    }
    auto* field = std::get_if<FieldTick>(&*frame);
    require(field != nullptr, "Network trace expected FieldTick or RaceDone");
    check_field(*field, ticks_, lobby_.rules.ticks, lobby_.seats.size(), disconnected_);
    const auto check = expect_frame<StateCheck>(input_, "Network trace expected StateCheck");
    require(check.tick == ticks_ + 1, "Network trace checksum tick out of sequence");
    ++ticks_;
    disconnected_ = field->disconnected;
    checksum_ = check.checksum;
    return NetworkTraceTick{std::move(*field), checksum_};
}
} // namespace boarder
