#include "test_framework.h"

#include <cstdint>
#include <string>
#include <string_view>

#include "krdbg/io_log.h"

namespace {

using krdbg::DebugIoChannel;
using krdbg::DebugIoLog;

}  // namespace

KRDBG_TEST(io_log_appends_bounded_ordered_chunks_with_attribution) {
    DebugIoLog log;
    std::string bytes(5000, 'x');
    log.append(DebugIoChannel::Stdout, bytes, 17, 0x1000);
    const auto& events = log.events(DebugIoChannel::Stdout);
    CHECK(events.size() == 2);
    CHECK(events[0].seq == 1);
    CHECK(events[1].seq == 2);
    CHECK(events[0].offset == 0);
    CHECK(events[1].offset == DebugIoLog::kMaxChunkBytes);
    CHECK(events[0].text.size() == DebugIoLog::kMaxChunkBytes);
    CHECK(events[1].text.size() == 5000 - DebugIoLog::kMaxChunkBytes);
    CHECK(events[0].instructions == 17);
    CHECK(events[1].instructions == 17);
    CHECK(events[0].pc == 0x1000);
    const krdbg::DebugIoChannelState state =
        log.state(DebugIoChannel::Stdout);
    CHECK(state.total_bytes == 5000);
    CHECK(state.retained_bytes == 5000);
    CHECK(state.dropped_bytes == 0);
    CHECK(state.earliest_offset == 0);
    CHECK(log.events(DebugIoChannel::Stderr).empty());
}

KRDBG_TEST(io_log_channels_have_independent_offsets_and_shared_sequence) {
    DebugIoLog log;
    log.append(DebugIoChannel::Stdout, "abc", 1, 0x10);
    log.append(DebugIoChannel::Display, "abc", 1, 0x10);
    log.append(DebugIoChannel::Stdout, "de", 2, 0x20);
    CHECK(log.state(DebugIoChannel::Stdout).total_bytes == 5);
    CHECK(log.state(DebugIoChannel::Display).total_bytes == 3);
    CHECK(log.events(DebugIoChannel::Stdout)[0].seq == 1);
    CHECK(log.events(DebugIoChannel::Display)[0].seq == 2);
    CHECK(log.events(DebugIoChannel::Stdout)[1].seq == 3);
    CHECK(log.events(DebugIoChannel::Stdout)[1].offset == 3);
    CHECK(log.events(DebugIoChannel::Display)[0].offset == 0);
}

KRDBG_TEST(io_log_ring_overflow_reports_dropped_bytes_and_earliest_offset) {
    DebugIoLog log;
    const std::string chunk(1024, 'z');
    for (int repeat = 0; repeat < 1100; ++repeat) {
        log.append(DebugIoChannel::Stderr, chunk,
                   static_cast<std::uint64_t>(repeat), 0x2000);
    }
    const krdbg::DebugIoChannelState state = log.state(DebugIoChannel::Stderr);
    CHECK(state.total_bytes == 1100ULL * 1024ULL);
    CHECK(state.retained_bytes <= DebugIoLog::kDefaultBufferBytes);
    CHECK(state.retained_bytes == 1024ULL * 1024ULL);
    CHECK(state.dropped_bytes == state.total_bytes - state.retained_bytes);
    CHECK(state.earliest_offset == state.dropped_bytes);
    CHECK(log.events(DebugIoChannel::Stderr).front().offset ==
          state.earliest_offset);
}

KRDBG_TEST(io_log_clear_starts_a_new_epoch) {
    DebugIoLog log;
    log.append(DebugIoChannel::Stdout, "before", 3, 0x10);
    log.clear();
    CHECK(log.events(DebugIoChannel::Stdout).empty());
    CHECK(log.state(DebugIoChannel::Stdout).total_bytes == 0);
    CHECK(log.next_seq() == 1);
    log.append(DebugIoChannel::Stdout, "after", 4, 0x20);
    CHECK(log.events(DebugIoChannel::Stdout)[0].seq == 1);
    CHECK(log.events(DebugIoChannel::Stdout)[0].instructions == 4);
}

KRDBG_TEST(io_log_channel_names_round_trip) {
    for (std::size_t index = 0; index < krdbg::kDebugIoChannelCount; ++index) {
        const DebugIoChannel channel = static_cast<DebugIoChannel>(index);
        DebugIoChannel parsed = DebugIoChannel::Stdout;
        CHECK(krdbg::parse_debug_io_channel(
            krdbg::debug_io_channel_name(channel), parsed));
        CHECK(parsed == channel);
    }
    DebugIoChannel parsed = DebugIoChannel::Stdout;
    CHECK(!krdbg::parse_debug_io_channel("not-a-channel", parsed));
}
