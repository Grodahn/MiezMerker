#pragma once
#if !defined(MM_DEV_UART_DIAG) || MM_DEV_UART_DIAG != 1
#error "Raw UART reader diagnostics are development-only and unavailable in production"
#endif
// Hardware-independent part of the #202 UART sniffer. It only groups received
// bytes into gap-delimited frames, counts line errors and formats bounded HEX
// diagnostics for the local USB console. It never parses chip numbers and has
// no path into Core, storage, BLE or HTTP.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace miezmerker::esp32::uart_diag {

// Longer bursts are split into continuation frames (flag "split").
inline constexpr std::size_t max_frame_bytes = 64;

enum FrameFlag : std::uint8_t {
    flag_framing = 1U << 0,
    flag_parity = 1U << 1,
    flag_overflow = 1U << 2,
    flag_break = 1U << 3,
    flag_split = 1U << 4,     // Buffer limit reached; the burst continues in the next frame.
};

enum class LineError { framing, parity, overflow, line_break };

struct Frame {
    std::uint32_t index{0};
    // Arrival times of the first/last driver chunk (esp_timer microseconds).
    // Resolution is the driver RX-timeout/event granularity, not per byte.
    std::uint64_t start_us{0}, end_us{0};
    // Time since the previous frame ended; unknown for the first frame and 0
    // for a split continuation.
    std::uint64_t gap_before_us{0};
    bool gap_known{false};
    std::uint8_t flags{0};
    std::size_t length{0};
    std::array<std::uint8_t, max_frame_bytes> bytes{};
};

struct Stats {
    std::uint64_t bytes{0}, frames{0}, framing_errors{0}, parity_errors{0};
    std::uint64_t overflows{0}, breaks{0}, splits{0};
};

struct FrameSink {
    virtual ~FrameSink() = default;
    virtual void frame(const Frame& frame) = 0;
};

class FrameAssembler {
public:
    // A frame ends after frame_gap_us without new bytes (or line errors).
    explicit FrameAssembler(std::uint64_t frame_gap_us) : gap_us_(frame_gap_us == 0 ? 1 : frame_gap_us) {}
    void feed(std::span<const std::uint8_t> bytes, std::uint64_t now_us, FrameSink& sink);
    void error(LineError error, std::uint64_t now_us, FrameSink& sink);
    // Emits the pending frame once the configured gap has elapsed.
    void poll(std::uint64_t now_us, FrameSink& sink);
    const Stats& stats() const { return stats_; }
private:
    void begin(std::uint64_t now_us, bool continuation);
    void emit(FrameSink& sink);
    std::uint64_t gap_us_;
    Stats stats_{};
    Frame pending_{};
    bool open_{false}, have_previous_{false}, split_pending_{false};
    std::uint8_t carried_flags_{0}; // Line errors seen while no frame was open.
    std::uint64_t last_activity_us_{0}, previous_end_us_{0}, carried_at_us_{0};
    std::uint32_t next_index_{1};
};

// At most max_per_second frame dumps per one-second window; the rest is
// counted so a misconfigured baud rate cannot flood the console.
class DumpLimiter {
public:
    explicit DumpLimiter(std::uint32_t max_per_second) : max_(max_per_second == 0 ? 1 : max_per_second) {}
    bool allow(std::uint64_t now_us);
    // Suppressed since the last allowed dump; resets the counter.
    std::uint32_t take_suppressed();
    std::uint64_t suppressed_total() const { return total_suppressed_; }
private:
    std::uint32_t max_;
    std::uint32_t used_{0}, suppressed_{0};
    std::uint64_t window_start_us_{0}, total_suppressed_{0};
    bool started_{false};
};

std::string format_flags(std::uint8_t flags);
// "frame=3 t_ms=… gap_ms=… len=… flags=… hex=… ascii=…" (local USB log only).
std::string format_frame(const Frame& frame, std::uint32_t suppressed_before);
std::string format_stats(const Stats& stats, std::uint64_t suppressed_total);

} // namespace miezmerker::esp32::uart_diag
