#include "miezmerker/dev_uart_diag.hpp"
#include <cinttypes>
#include <cstdio>

namespace miezmerker::esp32::uart_diag {
namespace {
std::uint8_t flag_for(LineError error) {
    switch (error) {
    case LineError::framing: return flag_framing;
    case LineError::parity: return flag_parity;
    case LineError::overflow: return flag_overflow;
    case LineError::line_break: return flag_break;
    }
    return 0;
}
void append_ms(std::string& out, std::uint64_t us) {
    char text[32];
    std::snprintf(text, sizeof(text), "%" PRIu64 ".%03u", us / 1000, static_cast<unsigned>(us % 1000));
    out += text;
}
} // namespace

void FrameAssembler::begin(std::uint64_t now_us, bool continuation) {
    pending_ = Frame{};
    pending_.index = next_index_++;
    pending_.start_us = pending_.end_us = now_us;
    pending_.flags = carried_flags_;
    carried_flags_ = 0;
    if (continuation) {
        pending_.gap_known = true;
    } else if (have_previous_) {
        pending_.gap_known = true;
        pending_.gap_before_us = now_us >= previous_end_us_ ? now_us - previous_end_us_ : 0;
    }
    open_ = true;
}

void FrameAssembler::emit(FrameSink& sink) {
    ++stats_.frames;
    previous_end_us_ = pending_.end_us;
    have_previous_ = true;
    open_ = false;
    sink.frame(pending_);
}

void FrameAssembler::poll(std::uint64_t now_us, FrameSink& sink) {
    const bool idle = now_us - last_activity_us_ >= gap_us_;
    if (idle) split_pending_ = false; // A pause after a split starts a new frame.
    if (open_) {
        if (idle) emit(sink);
        return;
    }
    if (carried_flags_ != 0 && now_us - carried_at_us_ >= gap_us_) {
        // Line errors without any received byte still become visible.
        begin(carried_at_us_, false);
        emit(sink);
    }
}

void FrameAssembler::feed(std::span<const std::uint8_t> bytes, std::uint64_t now_us, FrameSink& sink) {
    if (bytes.empty()) return;
    poll(now_us, sink);
    for (const auto byte : bytes) {
        if (!open_) begin(now_us, split_pending_);
        split_pending_ = false;
        pending_.bytes[pending_.length++] = byte;
        pending_.end_us = now_us;
        ++stats_.bytes;
        if (pending_.length == max_frame_bytes) {
            pending_.flags |= flag_split;
            ++stats_.splits;
            emit(sink);
            split_pending_ = true;
        }
    }
    last_activity_us_ = now_us;
}

void FrameAssembler::error(LineError error, std::uint64_t now_us, FrameSink& sink) {
    switch (error) {
    case LineError::framing: ++stats_.framing_errors; break;
    case LineError::parity: ++stats_.parity_errors; break;
    case LineError::overflow: ++stats_.overflows; break;
    case LineError::line_break: ++stats_.breaks; break;
    }
    poll(now_us, sink);
    if (open_) {
        pending_.flags |= flag_for(error);
    } else {
        if (carried_flags_ == 0) carried_at_us_ = now_us;
        carried_flags_ |= flag_for(error);
    }
}

bool DumpLimiter::allow(std::uint64_t now_us) {
    if (!started_ || now_us < window_start_us_ || now_us - window_start_us_ >= 1000000) {
        started_ = true;
        window_start_us_ = now_us;
        used_ = 0;
    }
    if (used_ < max_) {
        ++used_;
        return true;
    }
    ++suppressed_;
    ++total_suppressed_;
    return false;
}

std::uint32_t DumpLimiter::take_suppressed() {
    const auto value = suppressed_;
    suppressed_ = 0;
    return value;
}

std::string format_flags(std::uint8_t flags) {
    if (flags == 0) return "none";
    std::string out;
    constexpr struct { std::uint8_t flag; const char* name; } names[] = {
        {flag_framing, "framing"}, {flag_parity, "parity"}, {flag_overflow, "overflow"},
        {flag_break, "break"}, {flag_split, "split"}};
    for (const auto& entry : names) {
        if ((flags & entry.flag) == 0) continue;
        if (!out.empty()) out += ',';
        out += entry.name;
    }
    return out;
}

std::string format_frame(const Frame& frame, std::uint32_t suppressed_before) {
    std::string out = "frame=" + std::to_string(frame.index) + " t_ms=";
    append_ms(out, frame.start_us);
    out += " gap_ms=";
    if (frame.gap_known) append_ms(out, frame.gap_before_us);
    else out += '-';
    out += " len=" + std::to_string(frame.length) + " flags=" + format_flags(frame.flags);
    if (suppressed_before != 0) out += " suppressed_before=" + std::to_string(suppressed_before);
    out += " hex=";
    static constexpr char digits[] = "0123456789ABCDEF";
    for (std::size_t i = 0; i < frame.length; ++i) {
        if (i != 0) out += ' ';
        out += digits[frame.bytes[i] >> 4];
        out += digits[frame.bytes[i] & 0x0F];
    }
    if (frame.length == 0) out += '-';
    out += " ascii=";
    for (std::size_t i = 0; i < frame.length; ++i) {
        const auto byte = frame.bytes[i];
        out += byte >= 0x21 && byte <= 0x7E ? static_cast<char>(byte) : '.';
    }
    if (frame.length == 0) out += '-';
    return out;
}

std::string format_stats(const Stats& stats, std::uint64_t suppressed_total) {
    char text[256];
    std::snprintf(text, sizeof(text),
        "bytes=%" PRIu64 " frames=%" PRIu64 " framing_errors=%" PRIu64 " parity_errors=%" PRIu64
        " overflows=%" PRIu64 " breaks=%" PRIu64 " splits=%" PRIu64 " suppressed=%" PRIu64,
        stats.bytes, stats.frames, stats.framing_errors, stats.parity_errors, stats.overflows,
        stats.breaks, stats.splits, suppressed_total);
    return text;
}

} // namespace miezmerker::esp32::uart_diag
