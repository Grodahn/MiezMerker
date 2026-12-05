// Host tests for the #202 development UART sniffer logic. Synthetic bytes here
// only verify buffering/formatting; they never confirm a reader protocol.
#include "miezmerker/dev_uart_diag.hpp"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
using namespace miezmerker::esp32::uart_diag;
namespace {
struct Collect : FrameSink {
    std::vector<Frame> frames;
    void frame(const Frame& frame) override { frames.push_back(frame); }
};
std::vector<std::uint8_t> bytes(std::initializer_list<int> values) {
    std::vector<std::uint8_t> out;
    for (const int value : values) out.push_back(static_cast<std::uint8_t>(value));
    return out;
}
bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void gap_delimits_frames() {
    FrameAssembler assembler(20000); Collect sink;
    const auto first = bytes({0x02, 0x41});
    const auto second = bytes({0x42, 0x03});
    assembler.feed(first, 1000, sink);
    assembler.feed(second, 15000, sink); // 14 ms later: same frame.
    assembler.poll(34999, sink);         // Gap not yet elapsed since last bytes.
    assert(sink.frames.empty());
    assembler.poll(35000, sink);
    assert(sink.frames.size() == 1);
    const auto& frame = sink.frames[0];
    assert(frame.index == 1 && frame.length == 4 && frame.flags == 0 && !frame.gap_known);
    assert(frame.start_us == 1000 && frame.end_us == 15000);
    assert(frame.bytes[0] == 0x02 && frame.bytes[3] == 0x03);
    // Next burst reports the inter-frame gap; feed also flushes a stale frame.
    assembler.feed(first, 265000, sink);
    assembler.feed(second, 400000, sink);
    assert(sink.frames.size() == 2);
    assert(sink.frames[1].index == 2 && sink.frames[1].gap_known && sink.frames[1].gap_before_us == 250000);
    assert(sink.frames[1].length == 2);
    assembler.poll(420000, sink);
    assert(sink.frames.size() == 3 && sink.frames[2].gap_before_us == 135000);
    assert(assembler.stats().bytes == 8 && assembler.stats().frames == 3);
}

void long_bursts_split_without_loss() {
    FrameAssembler assembler(20000); Collect sink;
    std::vector<std::uint8_t> burst(max_frame_bytes * 2 + 5);
    for (std::size_t i = 0; i < burst.size(); ++i) burst[i] = static_cast<std::uint8_t>(i);
    assembler.feed(burst, 5000, sink);
    assert(sink.frames.size() == 2);
    assert(sink.frames[0].flags == flag_split && sink.frames[0].length == max_frame_bytes);
    assert(sink.frames[1].flags == flag_split && sink.frames[1].gap_known && sink.frames[1].gap_before_us == 0);
    assembler.poll(25000, sink);
    assert(sink.frames.size() == 3 && sink.frames[2].length == 5 && sink.frames[2].flags == 0);
    assert(sink.frames[2].bytes[4] == static_cast<std::uint8_t>(burst.size() - 1));
    assert(assembler.stats().bytes == burst.size() && assembler.stats().splits == 2);
    // A split exactly at a chunk end continues only while the line stays busy.
    FrameAssembler exact(20000); Collect exact_sink;
    const std::vector<std::uint8_t> full(max_frame_bytes, 0x55);
    exact.feed(full, 0, exact_sink);
    exact.feed(bytes({0x01}), 5000, exact_sink);
    exact.feed(full, 100000, exact_sink);
    exact.feed(bytes({0x02}), 200000, exact_sink);
    exact.poll(300000, exact_sink);
    assert(exact_sink.frames.size() == 4);
    assert(exact_sink.frames[1].gap_known && exact_sink.frames[1].gap_before_us == 0);
    assert(exact_sink.frames[3].gap_before_us == 100000);
}

void line_errors_are_visible() {
    FrameAssembler assembler(20000); Collect sink;
    // Errors before data annotate the following frame.
    assembler.error(LineError::framing, 1000, sink);
    assembler.feed(bytes({0xFF}), 2000, sink);
    assembler.error(LineError::parity, 2500, sink);
    assembler.poll(30000, sink);
    assert(sink.frames.size() == 1 && sink.frames[0].flags == (flag_framing | flag_parity));
    // Errors without bytes (e.g. inverted RS-232 idle level) form an empty frame.
    assembler.error(LineError::line_break, 100000, sink);
    assembler.error(LineError::overflow, 101000, sink);
    assembler.poll(119999, sink);
    assert(sink.frames.size() == 1);
    assembler.poll(120000, sink);
    assert(sink.frames.size() == 2 && sink.frames[1].length == 0);
    assert(sink.frames[1].flags == (flag_break | flag_overflow) && sink.frames[1].start_us == 100000);
    // A stale open frame is closed before a late error is attributed.
    assembler.feed(bytes({0x10}), 200000, sink);
    assembler.error(LineError::overflow, 300000, sink);
    assert(sink.frames.size() == 3 && sink.frames[2].flags == 0);
    assembler.poll(400000, sink);
    assert(sink.frames.size() == 4 && sink.frames[3].flags == flag_overflow);
    const auto& stats = assembler.stats();
    assert(stats.framing_errors == 1 && stats.parity_errors == 1 && stats.breaks == 1 && stats.overflows == 2);
}

void dumps_are_rate_limited() {
    DumpLimiter limiter(2);
    assert(limiter.allow(0) && limiter.allow(10) && !limiter.allow(20) && !limiter.allow(999999));
    assert(limiter.suppressed_total() == 2);
    assert(limiter.allow(1000000));
    assert(limiter.take_suppressed() == 2 && limiter.take_suppressed() == 0);
    assert(limiter.suppressed_total() == 2);
    DumpLimiter zero(0); // Never zero output: at least one dump per second.
    assert(zero.allow(0) && !zero.allow(1));
}

void formatting_is_bounded_hex() {
    Frame frame;
    frame.index = 7; frame.start_us = 1234567; frame.gap_known = true; frame.gap_before_us = 250000;
    frame.flags = flag_framing | flag_split; frame.length = 4;
    frame.bytes[0] = 0x02; frame.bytes[1] = 0x41; frame.bytes[2] = 0x20; frame.bytes[3] = 0xFF;
    const auto text = format_frame(frame, 3);
    assert(text == "frame=7 t_ms=1234.567 gap_ms=250.000 len=4 flags=framing,split suppressed_before=3 hex=02 41 20 FF ascii=.A..");
    Frame empty; empty.index = 1;
    assert(format_frame(empty, 0) == "frame=1 t_ms=0.000 gap_ms=- len=0 flags=none hex=- ascii=-");
    Frame full; full.length = max_frame_bytes; full.bytes.fill(0xAB);
    assert(format_frame(full, 0).size() < 400);
    assert(format_flags(flag_parity | flag_overflow | flag_break) == "parity,overflow,break");
    Stats stats; stats.bytes = 9; stats.frames = 2; stats.overflows = 1;
    const auto line = format_stats(stats, 4);
    assert(contains(line, "bytes=9 frames=2") && contains(line, "overflows=1") && contains(line, "suppressed=4"));
}
} // namespace

int main() {
    gap_delimits_frames();
    long_bursts_split_without_loss();
    line_errors_are_visible();
    dumps_are_rate_limited();
    formatting_is_bounded_hex();
    std::cout << "esp32 development UART diagnostics tests passed\n";
}
