#include "miezmerker/rfid_uart_reader.hpp"
#include <algorithm>

namespace miezmerker::esp32::rfid {
namespace {
// Uppercase only: the measured MM-RFID-0001 frames use '0'..'9', 'A'..'F'.
int hex_value(std::uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The module sends the least significant hex digit first.
bool reversed_hex(std::span<const std::uint8_t, frame_size> frame, std::size_t first, std::size_t count,
                  std::uint64_t& out) {
    out = 0;
    for (std::size_t i = first + count; i-- > first;) {
        const int value = hex_value(frame[i]);
        if (value < 0) return false;
        out = (out << 4) | static_cast<std::uint64_t>(value);
    }
    return true;
}

std::string zero_padded(std::uint64_t value, std::size_t width) {
    std::string text(width, '0');
    for (std::size_t i = width; i-- > 0 && value != 0;) {
        text[i] = static_cast<char>('0' + value % 10);
        value /= 10;
    }
    return text;
}
} // namespace

FrameStatus decode_frame(std::span<const std::uint8_t, frame_size> frame, ChipNumber& out) {
    if (frame[0] != stx || frame[frame_size - 1] != etx) return FrameStatus::bad_framing;
    std::uint8_t checksum = 0;
    for (std::size_t i = 1; i <= 26; ++i) checksum = static_cast<std::uint8_t>(checksum ^ frame[i]);
    if (frame[27] != checksum) return FrameStatus::bad_checksum;
    if (frame[28] != static_cast<std::uint8_t>(~checksum)) return FrameStatus::bad_checksum_inverse;
    std::uint64_t national = 0, country = 0;
    if (!reversed_hex(frame, 1, 10, national) || !reversed_hex(frame, 11, 4, country)) {
        return FrameStatus::bad_character;
    }
    for (std::size_t i = 15; i <= 16; ++i) {  // Data-block and animal-application flags.
        if (frame[i] != '0' && frame[i] != '1') return FrameStatus::bad_character;
    }
    for (std::size_t i = 17; i <= 26; ++i) {  // Reserved/extended data (unused).
        if (hex_value(frame[i]) < 0) return FrameStatus::bad_character;
    }
    if (national > max_national_id || country > max_country_code) return FrameStatus::out_of_range;
    out.country = static_cast<std::uint16_t>(country);
    out.national_id = national;
    return FrameStatus::ok;
}

std::string canonical_chip_id(const ChipNumber& chip) {
    return zero_padded(chip.country, 3) + zero_padded(chip.national_id, 12);
}

std::optional<ChipNumber> FrameStream::push(std::uint8_t byte) {
    ++stats_.bytes;
    if (length_ == 0 && byte != stx) {
        ++stats_.discarded_bytes;
        return std::nullopt;
    }
    buffer_[length_++] = byte;
    if (length_ < frame_size) return std::nullopt;
    ChipNumber chip;
    switch (decode_frame(buffer_, chip)) {
    case FrameStatus::ok:
        ++stats_.frames_ok;
        length_ = 0;
        buffer_.fill(0);  // Do not retain raw chip digits after the hand-over.
        return chip;
    case FrameStatus::bad_framing: ++stats_.rejected_framing; break;
    case FrameStatus::bad_checksum:
    case FrameStatus::bad_checksum_inverse: ++stats_.rejected_checksum; break;
    case FrameStatus::bad_character: ++stats_.rejected_character; break;
    case FrameStatus::out_of_range: ++stats_.rejected_range; break;
    }
    resync();
    return std::nullopt;
}

void FrameStream::resync() {
    // Restart at the next STX after the rejected candidate's own STX.
    const auto begin = buffer_.begin() + 1, end = buffer_.begin() + static_cast<std::ptrdiff_t>(length_);
    const auto next = std::find(begin, end, stx);
    const auto dropped = static_cast<std::size_t>(next - buffer_.begin());
    stats_.discarded_bytes += dropped;
    std::copy(next, end, buffer_.begin());
    length_ -= dropped;
}

void FrameStream::discard() {
    stats_.discarded_bytes += length_;
    length_ = 0;
}

std::optional<std::string> UartRfidReader::poll() {
    const std::uint8_t errors = source_.take_line_errors();
    if (errors != line_error_none) {
        if ((errors & line_error_signal) != 0) ++stream_.stats().line_errors;
        if ((errors & line_error_overflow) != 0) ++stream_.stats().overflows;
        stream_.discard();  // Never join bytes across lost or corrupted input.
    }
    std::array<std::uint8_t, frame_size> chunk{};
    std::size_t budget = max_bytes_per_poll;
    while (budget != 0) {
        // Never read past the byte that can complete the current candidate, so
        // a following frame stays in the source for the next poll.
        const std::size_t want = std::min(stream_.wanted(), budget);
        const std::size_t got = std::min(source_.read(std::span<std::uint8_t>(chunk.data(), want)), want);
        if (got == 0) break;
        budget -= got;
        for (std::size_t i = 0; i < got; ++i) {
            if (const auto chip = stream_.push(chunk[i])) return canonical_chip_id(*chip);
        }
    }
    return std::nullopt;
}

} // namespace miezmerker::esp32::rfid
