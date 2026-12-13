#pragma once
// Production UART RFID reader (#203), hardware-independent part.
//
// - Module registry: an explicitly configured module type ID from
//   hardware/rfid-modules selects exactly one decoder/UART profile. Unknown IDs
//   have no profile (fail closed); there is no autodetection or fallback.
// - Board pin check: the RX GPIO is board wiring, never a module property.
// - MM-RFID-0001 decoder: 30-byte STX/ETX frame measured in #202
//   (hardware/rfid-spike/README.md), XOR + complement checksum, reversed ASCII
//   hex digits; only fully validated frames become a canonical 15-digit
//   ISO 11784 decimal number (3-digit country/manufacturer + 12-digit national ID).
// - UartRfidReader: RfidReader adapter over a non-blocking byte source. It
//   never stores, queues or logs chip numbers; capture stays in Core::poll_reader.
// No ESP-IDF headers: the UART1 driver adapter lives in idf/main/rfid_uart1.cpp.
#include "miezmerker/ports.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace miezmerker::esp32::rfid {

enum class DecoderProfile : std::uint8_t { fdxb_ascii_hex_30 = 1 };
enum class Parity : std::uint8_t { none, even, odd };

struct UartFormat {
    std::uint32_t baud;
    std::uint8_t data_bits;
    Parity parity;
    std::uint8_t stop_bits;
};

struct ModuleProfile {
    std::string_view module_id;     // Stable type ID from hardware/rfid-modules.
    DecoderProfile decoder;
    std::string_view decoder_name;  // Diagnostic name, no chip data.
    UartFormat uart;
};

// One entry per registered module type with a confirmed protocol. A new type
// with an identical, measured protocol reuses an existing decoder profile.
inline constexpr std::array<ModuleProfile, 1> module_registry{{
    {"MM-RFID-0001", DecoderProfile::fdxb_ascii_hex_30, "fdxb-ascii-hex-30", {9600, 8, Parity::none, 1}},
}};

// Exact, case-sensitive match; nullptr for unknown/unsupported IDs.
constexpr const ModuleProfile* find_module(std::string_view module_id) {
    for (const auto& module : module_registry) {
        if (module.module_id == module_id) return &module;
    }
    return nullptr;
}

// Compile-time configuration check (avoids pointer-to-nullptr comparisons).
constexpr bool is_registered_module(std::string_view module_id) {
    for (const auto& module : module_registry) {
        if (module.module_id == module_id) return true;
    }
    return false;
}

enum class PinCheck : std::uint8_t {
    ok,
    out_of_range,          // Outside GPIO0..10 (USB 18/19, flash 12..17, nonexistent).
    strapping,             // GPIO2/8/9 strapping/BOOT pins.
    conflicts_dev_button,  // Same GPIO as the #112 development button.
    conflicts_uart_diag,   // #202 raw diagnostics also owns UART1 RX.
};

// dev_button_pin < 0 means the #112 button is disabled.
constexpr PinCheck check_rx_pin(int rx_pin, int dev_button_pin, bool uart_diag_enabled) {
    if (rx_pin < 0 || rx_pin > 10) return PinCheck::out_of_range;
    if (rx_pin == 2 || rx_pin == 8 || rx_pin == 9) return PinCheck::strapping;
    if (dev_button_pin >= 0 && rx_pin == dev_button_pin) return PinCheck::conflicts_dev_button;
    if (uart_diag_enabled) return PinCheck::conflicts_uart_diag;
    return PinCheck::ok;
}

inline constexpr std::size_t frame_size = 30;
inline constexpr std::uint8_t stx = 0x02;
inline constexpr std::uint8_t etx = 0x03;
inline constexpr std::uint64_t max_national_id = (std::uint64_t{1} << 38) - 1;
// FDX-B carries 10 bits (<= 1023), but the canonical 15-digit decimal form
// only represents 000..999; 1000..1023 are rejected instead of widened.
inline constexpr std::uint16_t max_country_code = 999;

enum class FrameStatus : std::uint8_t {
    ok,
    bad_framing,           // STX/ETX missing.
    bad_checksum,          // Byte 27 != XOR of bytes 1..26.
    bad_checksum_inverse,  // Byte 28 != ~byte 27.
    bad_character,         // Non-uppercase-hex digit or flag not '0'/'1'.
    out_of_range,          // National ID > 2^38-1 or country > 999.
};

struct ChipNumber {
    std::uint16_t country{0};
    std::uint64_t national_id{0};
};

FrameStatus decode_frame(std::span<const std::uint8_t, frame_size> frame, ChipNumber& out);
// "CCCNNNNNNNNNNNN": zero-padded country (3) + national ID (12).
std::string canonical_chip_id(const ChipNumber& chip);

struct StreamStats {
    std::uint64_t bytes{0}, frames_ok{0}, rejected_framing{0}, rejected_checksum{0};
    std::uint64_t rejected_character{0}, rejected_range{0}, discarded_bytes{0};
    std::uint64_t line_errors{0}, overflows{0};
    std::uint64_t rejected() const {
        return rejected_framing + rejected_checksum + rejected_character + rejected_range;
    }
};

// Byte-stream framer: skips bytes until STX, collects 30 bytes and decodes.
// An invalid candidate resynchronizes on the next STX inside the buffered
// bytes, so noise or a truncated frame cannot hide a following valid frame.
// No inter-byte timeout: read times are poll times, not UART arrival times.
class FrameStream {
public:
    // Returns a chip number when this byte completed a valid frame.
    std::optional<ChipNumber> push(std::uint8_t byte);
    // Bytes still needed before the current candidate can complete.
    std::size_t wanted() const { return frame_size - length_; }
    // Discards a partial frame after a UART line error or overflow.
    void discard();
    StreamStats& stats() { return stats_; }
    const StreamStats& stats() const { return stats_; }
private:
    void resync();
    std::array<std::uint8_t, frame_size> buffer_{};
    std::size_t length_{0};
    StreamStats stats_{};
};

enum LineError : std::uint8_t { line_error_none = 0, line_error_signal = 1U << 0, line_error_overflow = 1U << 1 };

// Non-blocking receive-only byte source (ESP-IDF UART1 in firmware).
struct UartByteSource {
    virtual ~UartByteSource() = default;
    // Copies up to out.size() already received bytes; never waits.
    virtual std::size_t read(std::span<std::uint8_t> out) = 0;
    // Returns and clears LineError flags since the last call. On any flag the
    // source has already discarded its buffered input.
    virtual std::uint8_t take_line_errors() = 0;
};

class UartRfidReader final : public RfidReader {
public:
    // Bounds the work per poll so a byte burst cannot stall the main loop/BLE.
    static constexpr std::size_t max_bytes_per_poll = 256;
    explicit UartRfidReader(UartByteSource& source) : source_(source) {}
    // At most one canonical chip ID per call; later frames stay in the source.
    std::optional<std::string> poll() override;
    const StreamStats& stats() const { return stream_.stats(); }
private:
    UartByteSource& source_;
    FrameStream stream_;
};

} // namespace miezmerker::esp32::rfid
