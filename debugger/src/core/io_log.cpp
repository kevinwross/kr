#include "krdbg/io_log.h"

#include <algorithm>

namespace krdbg {
namespace {

std::size_t channel_index(DebugIoChannel channel) {
    return static_cast<std::size_t>(channel);
}

}  // namespace

const char* debug_io_channel_name(DebugIoChannel channel) noexcept {
    switch (channel) {
    case DebugIoChannel::Stdout: return "stdout";
    case DebugIoChannel::Stderr: return "stderr";
    case DebugIoChannel::Display: return "display";
    case DebugIoChannel::Console: return "console";
    case DebugIoChannel::Stdin: return "stdin";
    case DebugIoChannel::ConsoleIn: return "console-in";
    case DebugIoChannel::Count: break;
    }
    return "unknown";
}

bool parse_debug_io_channel(std::string_view name,
                            DebugIoChannel& channel) noexcept {
    for (std::size_t index = 0; index < kDebugIoChannelCount; ++index) {
        const DebugIoChannel candidate = static_cast<DebugIoChannel>(index);
        if (name == debug_io_channel_name(candidate)) {
            channel = candidate;
            return true;
        }
    }
    return false;
}

std::string debug_io_display_bytes(std::uint16_t code) {
    if (code <= 0xFF) {
        return std::string(1, static_cast<char>(code));
    }
    std::string out;
    if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
    return out;
}

void DebugIoLog::clear() {
    for (Channel& channel : channels_) {
        channel = Channel{};
    }
    next_seq_ = 1;
}

void DebugIoLog::append(DebugIoChannel channel, std::string_view bytes,
                        std::uint64_t instructions, std::uint64_t pc) {
    if (bytes.empty() || channel >= DebugIoChannel::Count) {
        return;
    }
    Channel& entry = channels_[channel_index(channel)];
    std::size_t position = 0;
    while (position < bytes.size()) {
        const std::size_t length =
            std::min(kMaxChunkBytes, bytes.size() - position);
        DebugIoEvent event;
        event.seq = next_seq_++;
        event.channel = channel;
        event.offset = entry.total_bytes;
        event.text.assign(bytes.substr(position, length));
        event.instructions = instructions;
        event.pc = pc;
        entry.total_bytes += length;
        entry.retained_bytes += length;
        entry.events.push_back(std::move(event));
        position += length;
        while (entry.retained_bytes > kDefaultBufferBytes &&
               !entry.events.empty()) {
            const std::size_t evicted = entry.events.front().text.size();
            entry.dropped_bytes += evicted;
            entry.retained_bytes -= evicted;
            entry.events.pop_front();
        }
    }
}

DebugIoChannelState DebugIoLog::state(DebugIoChannel channel) const {
    if (channel >= DebugIoChannel::Count) {
        return {};
    }
    const Channel& entry = channels_[channel_index(channel)];
    DebugIoChannelState state;
    state.total_bytes = entry.total_bytes;
    state.dropped_bytes = entry.dropped_bytes;
    state.earliest_offset =
        entry.events.empty() ? entry.total_bytes : entry.events.front().offset;
    state.retained_bytes = entry.retained_bytes;
    return state;
}

const std::deque<DebugIoEvent>& DebugIoLog::events(
    DebugIoChannel channel) const {
    static const std::deque<DebugIoEvent> empty;
    if (channel >= DebugIoChannel::Count) {
        return empty;
    }
    return channels_[channel_index(channel)].events;
}

}  // namespace krdbg
