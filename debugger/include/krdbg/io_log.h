#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace krdbg {

// Guest-facing stream names used by the debugger I/O tee. The enum is the
// canonical channel id; names are the wire spelling.
enum class DebugIoChannel : std::uint8_t {
    Stdout = 0,
    Stderr,
    Display,
    Console,
    Stdin,
    ConsoleIn,
    Count,
};

inline constexpr std::size_t kDebugIoChannelCount =
    static_cast<std::size_t>(DebugIoChannel::Count);

[[nodiscard]] const char* debug_io_channel_name(DebugIoChannel channel) noexcept;
[[nodiscard]] bool parse_debug_io_channel(std::string_view name,
                                           DebugIoChannel& channel) noexcept;
// Encodes one display cell code as the bytes appended to the display channel.
// Codes up to 0xFF are the original guest byte (the common ASCII case); wider
// codes use UTF-8 so the JSON text stays valid.
[[nodiscard]] std::string debug_io_display_bytes(std::uint16_t code);

struct DebugIoEvent {
    std::uint64_t seq = 0;       // global monotonic ordering across channels
    DebugIoChannel channel = DebugIoChannel::Stdout;
    std::uint64_t offset = 0;    // byte offset in this channel view
    std::string text;            // raw bytes captured from the guest
    std::uint64_t instructions = 0;  // session-relative retired count at write
    std::uint64_t pc = 0;
};

struct DebugIoChannelState {
    std::uint64_t total_bytes = 0;    // bytes ever appended in this epoch
    std::uint64_t dropped_bytes = 0;  // bytes evicted from the ring
    std::uint64_t earliest_offset = 0;  // first retained byte (== total if empty)
    std::size_t retained_bytes = 0;
};

// The tee is a bounded, in-memory observer. It never blocks and never changes
// guest output. Each channel keeps a 1 MiB ring of complete event chunks;
// events are split into bounded chunks at append time so a large write cannot
// pin an oversized response.
class DebugIoLog {
public:
    static constexpr std::size_t kDefaultBufferBytes = 1024 * 1024;
    static constexpr std::size_t kMaxChunkBytes = 4096;

    DebugIoLog() = default;
    DebugIoLog(const DebugIoLog&) = delete;
    DebugIoLog& operator=(const DebugIoLog&) = delete;

    // Starts a new epoch: clears every channel and resets seq to 1.
    void clear();
    // Appends raw bytes to one channel. instructions is the session-relative
    // retired-instruction count at the moment of the write; pc is the guest PC
    // of the instruction that produced it.
    void append(DebugIoChannel channel, std::string_view bytes,
                std::uint64_t instructions, std::uint64_t pc);

    [[nodiscard]] DebugIoChannelState state(DebugIoChannel channel) const;
    [[nodiscard]] const std::deque<DebugIoEvent>& events(
        DebugIoChannel channel) const;
    [[nodiscard]] std::uint64_t next_seq() const noexcept { return next_seq_; }

private:
    struct Channel {
        std::deque<DebugIoEvent> events;
        std::uint64_t total_bytes = 0;
        std::uint64_t dropped_bytes = 0;
        std::size_t retained_bytes = 0;
    };

    std::array<Channel, kDebugIoChannelCount> channels_{};
    std::uint64_t next_seq_ = 1;
};

}  // namespace krdbg
