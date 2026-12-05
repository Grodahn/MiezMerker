// Host tests for the production UART RFID reader (#203). All frames are
// synthetic: country 999 is the ISO 11784 test-transponder code, and the
// "anonymized" vector keeps only the non-identifying bytes of the #202 capture
// (country 968, flags, reserved digits) with a made-up national ID.
#include "miezmerker/rfid_uart_reader.hpp"
#include "miezmerker/core.hpp"
#include "miezmerker/persistent_state.hpp"
#include "miezmerker/memory_stores.hpp"
#include "miezmerker/ble_codec.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <deque>
#include <iostream>
#include <limits>
#include <vector>

using namespace miezmerker;
using namespace miezmerker::esp32;
using namespace miezmerker::esp32::rfid;
namespace {
using Frame = std::vector<std::uint8_t>;

void fix_checksum(Frame& frame) {
    std::uint8_t x = 0;
    for (std::size_t i = 1; i <= 26; ++i) x = static_cast<std::uint8_t>(x ^ frame[i]);
    frame[27] = x;
    frame[28] = static_cast<std::uint8_t>(~x);
}

// Independent reference encoder: least significant hex digit first.
Frame make_frame(std::uint64_t country, std::uint64_t national) {
    char forward[16];
    std::snprintf(forward, sizeof(forward), "%010llX", static_cast<unsigned long long>(national));
    std::string id(forward);
    std::snprintf(forward, sizeof(forward), "%04llX", static_cast<unsigned long long>(country));
    std::string cc(forward);
    std::reverse(id.begin(), id.end());
    std::reverse(cc.begin(), cc.end());
    Frame frame{stx};
    for (char c : id + cc + "01" + "0000000000") frame.push_back(static_cast<std::uint8_t>(c));
    frame.resize(frame_size);
    frame[29] = etx;
    fix_checksum(frame);
    return frame;
}

FrameStatus decode(const Frame& frame, ChipNumber& chip) {
    assert(frame.size() == frame_size);
    return decode_frame(std::span<const std::uint8_t, frame_size>(frame.data(), frame_size), chip);
}

struct Source : UartByteSource {
    std::deque<std::uint8_t> bytes;
    std::uint8_t errors{line_error_none};
    std::size_t max_chunk{std::numeric_limits<std::size_t>::max()};
    std::size_t read(std::span<std::uint8_t> out) override {
        const std::size_t n = std::min({out.size(), bytes.size(), max_chunk});
        for (std::size_t i = 0; i < n; ++i) { out[i] = bytes.front(); bytes.pop_front(); }
        return n;
    }
    std::uint8_t take_line_errors() override { const auto e = errors; errors = line_error_none; return e; }
    void add(const Frame& frame) { bytes.insert(bytes.end(), frame.begin(), frame.end()); }
    // Models the IDF adapter: an error event flushes everything buffered so far.
    void line_error(std::uint8_t flag) { errors = static_cast<std::uint8_t>(errors | flag); bytes.clear(); }
};

void registry_and_pins() {
    const auto* module = find_module("MM-RFID-0001");
    assert(module != nullptr && module->decoder == DecoderProfile::fdxb_ascii_hex_30);
    assert(module->uart.baud == 9600 && module->uart.data_bits == 8 && module->uart.parity == Parity::none
        && module->uart.stop_bits == 1 && module->decoder_name == "fdxb-ascii-hex-30");
    static_assert(is_registered_module("MM-RFID-0001"), "registry lookup must be usable at compile time");
    static_assert(find_module("MM-RFID-0001")->uart.baud == 9600, "registry profile must be usable at compile time");
    for (const char* unknown : {"", "MM-RFID-0002", "mm-rfid-0001", "MM-RFID-0001 ", " MM-RFID-0001", "MM-RFID-000"})
        assert(find_module(unknown) == nullptr && !is_registered_module(unknown));
    assert(check_rx_pin(4, 3, false) == PinCheck::ok);
    assert(check_rx_pin(4, -1, false) == PinCheck::ok);
    assert(check_rx_pin(3, 3, false) == PinCheck::conflicts_dev_button);
    assert(check_rx_pin(4, 3, true) == PinCheck::conflicts_uart_diag);
    for (int pin : {2, 8, 9}) assert(check_rx_pin(pin, -1, false) == PinCheck::strapping);
    for (int pin : {-1, 11, 12, 18, 19, 21}) assert(check_rx_pin(pin, -1, false) == PinCheck::out_of_range);
}

void decoding() {
    // Hand-computed literal (independent of make_frame): country 999, national 12345678.
    const Frame literal{0x02, 0x45, 0x34, 0x31, 0x36, 0x43, 0x42, 0x30, 0x30, 0x30, 0x30, 0x37, 0x45, 0x33,
        0x30, 0x30, 0x31, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x07, 0xF8, 0x03};
    assert(literal == make_frame(999, 12345678));
    ChipNumber chip;
    assert(decode(literal, chip) == FrameStatus::ok && chip.country == 999 && chip.national_id == 12345678);
    assert(canonical_chip_id(chip) == "999000012345678");
    // Anonymized #202 structure: bytes 11..26 as captured ("8C30" = 968, flags 0/1).
    const auto anonymized = make_frame(968, 0x123456789ULL);
    assert(anonymized[11] == 0x38 && anonymized[12] == 0x43 && anonymized[13] == 0x33 && anonymized[14] == 0x30
        && anonymized[15] == 0x30 && anonymized[16] == 0x31);
    assert(decode(anonymized, chip) == FrameStatus::ok && canonical_chip_id(chip) == "968004886718345");
    // Leading zeros in both fields.
    assert(decode(make_frame(40, 42), chip) == FrameStatus::ok && canonical_chip_id(chip) == "040000000000042");
    assert(decode(make_frame(0, 0), chip) == FrameStatus::ok && canonical_chip_id(chip) == "000000000000000");
    // FDX-B / 15-digit bounds.
    assert(decode(make_frame(999, max_national_id), chip) == FrameStatus::ok);
    assert(canonical_chip_id(chip) == "999274877906943" && canonical_chip_id(chip).size() == 15);
    assert(decode(make_frame(999, max_national_id + 1), chip) == FrameStatus::out_of_range);
    assert(decode(make_frame(999, 0xFFFFFFFFFFULL), chip) == FrameStatus::out_of_range);
    assert(decode(make_frame(1000, 1), chip) == FrameStatus::out_of_range);
    assert(decode(make_frame(1023, 1), chip) == FrameStatus::out_of_range);
    assert(decode(make_frame(0xFFFF, 1), chip) == FrameStatus::out_of_range);
    // Checksum and its complement.
    auto bad = literal; bad[27] ^= 0x01;
    assert(decode(bad, chip) == FrameStatus::bad_checksum);
    bad = literal; bad[28] ^= 0x80;
    assert(decode(bad, chip) == FrameStatus::bad_checksum_inverse);
    bad = literal; bad[28] = bad[27];  // Checksum repeated instead of inverted.
    assert(decode(bad, chip) == FrameStatus::bad_checksum_inverse);
    bad = literal; bad[5] = '0';  // Payload corruption without a matching checksum.
    assert(decode(bad, chip) == FrameStatus::bad_checksum);
    // Framing.
    bad = literal; bad[0] = 0x00; assert(decode(bad, chip) == FrameStatus::bad_framing);
    bad = literal; bad[29] = 0x0D; assert(decode(bad, chip) == FrameStatus::bad_framing);
    // Characters, each with a correct checksum so only character validation rejects.
    for (std::size_t index : {1U, 10U, 11U, 14U, 17U, 26U}) {
        for (std::uint8_t c : {std::uint8_t{'c'}, std::uint8_t{'G'}, std::uint8_t{' '}, std::uint8_t{0x00},
                               std::uint8_t{0xFF}, std::uint8_t{'/'}, std::uint8_t{':'}, std::uint8_t{'@'}}) {
            bad = literal; bad[index] = c; fix_checksum(bad);
            assert(decode(bad, chip) == FrameStatus::bad_character);
        }
    }
    for (std::size_t index : {15U, 16U}) {
        for (std::uint8_t c : {std::uint8_t{'2'}, std::uint8_t{'A'}, std::uint8_t{' '}}) {
            bad = literal; bad[index] = c; fix_checksum(bad);
            assert(decode(bad, chip) == FrameStatus::bad_character);
        }
        bad = literal; bad[index] = index == 15 ? '1' : '0'; fix_checksum(bad);
        assert(decode(bad, chip) == FrameStatus::ok);
    }
    bad = literal; bad[20] = 'F'; fix_checksum(bad);  // Reserved digits are hex, ignored for the ID.
    assert(decode(bad, chip) == FrameStatus::ok && canonical_chip_id(chip) == "999000012345678");
}

std::vector<std::string> drain(UartRfidReader& reader, unsigned polls = 64) {
    std::vector<std::string> chips;
    for (unsigned i = 0; i < polls; ++i) if (auto chip = reader.poll()) chips.push_back(*chip);
    return chips;
}

void streaming() {
    const auto a = make_frame(999, 1), b = make_frame(999, 2);
    {   // Noise, truncated frame, valid frame: resynchronizes on the later STX.
        Source source; UartRfidReader reader(source);
        source.bytes = {0x00, 0xFF, 0x30, 0x03, 0x41};
        source.bytes.insert(source.bytes.end(), a.begin(), a.begin() + 17);  // Truncated.
        source.add(b);
        assert(drain(reader) == std::vector<std::string>{"999000000000002"});
        assert(reader.stats().frames_ok == 1 && reader.stats().rejected() == 1);
        assert(reader.stats().discarded_bytes == 5 + 17);
    }
    {   // Truncated frame at the very end stays pending without producing a read.
        Source source; UartRfidReader reader(source);
        source.bytes.insert(source.bytes.end(), a.begin(), a.begin() + 29);
        assert(drain(reader).empty());
        source.bytes.push_back(etx);
        assert(reader.poll() == "999000000000001");
    }
    {   // Several tags and repeats in one burst: one read per poll, in order, nothing lost.
        Source source; UartRfidReader reader(source);
        for (const auto* frame : {&a, &b, &a, &a}) source.add(*frame);
        assert(reader.poll() == "999000000000001");
        assert(source.bytes.size() == 3 * frame_size);  // Later frames stay in the source.
        assert(reader.poll() == "999000000000002");
        assert(reader.poll() == "999000000000001");
        assert(reader.poll() == "999000000000001");
        assert(!reader.poll() && reader.stats().frames_ok == 4);
    }
    {   // Byte-by-byte arrival.
        Source source; source.max_chunk = 1; UartRfidReader reader(source);
        source.add(a);
        assert(reader.poll() == "999000000000001");
    }
    {   // The framer keeps no raw bytes of a delivered frame.
        FrameStream stream;
        std::optional<ChipNumber> chip;
        for (auto byte : a) chip = stream.push(byte);
        assert(chip && chip->national_id == 1 && stream.wanted() == frame_size);
        // A following partial frame must not be completed with stale bytes.
        for (std::size_t i = 0; i + 1 < frame_size; ++i) assert(!stream.push(b[i]));
        assert(stream.push(b[frame_size - 1])->national_id == 2);
    }
    {   // Corrupted frame between valid ones produces nothing.
        Source source; UartRfidReader reader(source);
        auto corrupt = b; corrupt[6] ^= 0x01;
        source.add(a); source.add(corrupt); source.add(b);
        assert((drain(reader) == std::vector<std::string>{"999000000000001", "999000000000002"}));
        assert(reader.stats().rejected_checksum == 1);
    }
    {   // An STX inside a corrupted frame's binary checksum bytes resyncs safely.
        Frame tricky = make_frame(999, 3);
        tricky[27] = stx;  // Wrong checksum that looks like a frame start.
        Source source; UartRfidReader reader(source);
        source.add(tricky); source.add(a);
        assert(drain(reader) == std::vector<std::string>{"999000000000001"});
    }
    {   // Line error / overflow drops the partial frame; the next frame still decodes.
        Source source; UartRfidReader reader(source);
        source.bytes.insert(source.bytes.end(), a.begin(), a.begin() + 12);
        assert(!reader.poll());
        source.line_error(line_error_overflow);
        source.bytes.insert(source.bytes.end(), a.begin() + 12, a.end());  // Tail after the loss.
        source.add(b);
        assert(drain(reader) == std::vector<std::string>{"999000000000002"});
        assert(reader.stats().overflows == 1 && reader.stats().line_errors == 0);
        source.line_error(line_error_signal);
        source.add(a);
        assert(drain(reader) == std::vector<std::string>{"999000000000001"});
        assert(reader.stats().line_errors == 1);
    }
    {   // Pure noise burst: bounded work per poll, no read.
        Source source; UartRfidReader reader(source);
        for (int i = 0; i < 1000; ++i) source.bytes.push_back(static_cast<std::uint8_t>('0' + i % 10));
        assert(!reader.poll());
        assert(source.bytes.size() == 1000 - UartRfidReader::max_bytes_per_poll);
        assert(drain(reader).empty() && source.bytes.empty());
    }
    {   // Garbage full of STX bytes cannot form a read.
        Source source; UartRfidReader reader(source);
        for (int i = 0; i < 300; ++i) source.bytes.push_back(i % 3 == 0 ? stx : etx);
        source.add(a);
        assert(drain(reader) == std::vector<std::string>{"999000000000001"});
    }
}

struct Cell : AtomicBlob {
    Bytes data;
    BlobResult read(Bytes& out) override { out = data; return data.empty() ? BlobResult::missing : BlobResult::loaded; }
    bool replace(const Bytes& value) override { data = value; return true; }
};
struct Crypto : NodeCrypto {
    VerifiedClaim claim;
    bool generate_keypair(std::span<std::byte, 65> pub, std::span<std::byte, 32> priv) override {
        std::fill(pub.begin(), pub.end(), std::byte{1}); pub[0] = std::byte{4};
        std::fill(priv.begin(), priv.end(), std::byte{1}); return true;
    }
    bool sign(std::span<const std::byte, 32>, std::span<const std::byte>, std::span<std::byte, 64>) override { return false; }
    bool verify_claim(const std::string& receipt, VerifiedClaim& out) override { out = claim; return receipt == "fixture-receipt"; }
};
struct Mode : ClaimMode { bool active() const override { return true; } };
struct Time : ClaimClock { std::uint64_t epoch_ms() const override { return 0; } };

// Reader -> Core::poll_reader -> persistent RawObservation -> BLE record encoding.
void capture() {
    Cell id, log; ManualClock clock; Mode mode; Time time; Crypto crypto; FixedRandomSource random;
    PersistentIdentity identity_store(id); PersistentObservations observations(log);
    NodeIdentityManager identity(identity_store, mode, random, crypto, time);
    Core core(clock, observations, observations, identity, random);
    assert(core.initialize() && !identity.claimed());
    Source source; UartRfidReader reader(source);
    const auto a = make_frame(999, 1), b = make_frame(40, 2);

    // Unclaimed: a valid read is consumed and rejected, never queued for later.
    source.add(a);
    assert(core.poll_reader(reader) == RecordResult::REJECTED_UNCLAIMED);
    assert(!core.poll_reader(reader) && core.observation_count() == 0 && core.next_sequence() == 1);

    crypto.claim = {identity.identity().node_id, identity.identity().public_key,
        "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "Test", ""};
    assert(identity.apply_claim("fixture-receipt"));
    assert(!core.poll_reader(reader) && core.observation_count() == 0);

    // Invalid frames never create observations.
    auto bad = a; bad[27] ^= 0x01; source.add(bad);
    bad = a; bad[3] = 'x'; fix_checksum(bad); source.add(bad);
    source.add(make_frame(1000, 1));
    for (int i = 0; i < 8; ++i) assert(!core.poll_reader(reader));
    assert(core.observation_count() == 0 && core.next_sequence() == 1 && reader.stats().rejected() == 3);

    source.add(a);
    assert(core.poll_reader(reader) == RecordResult::RECORDED);
    clock.advance_monotonic_ms(1235);  // Fastest measured re-presentation interval.
    source.add(a); source.add(b);
    assert(core.poll_reader(reader) == RecordResult::DEBOUNCED);  // Existing 2000-ms Core window.
    assert(core.poll_reader(reader) == RecordResult::RECORDED);   // Other tags are independent.
    clock.advance_monotonic_ms(765);
    source.add(a);
    assert(core.poll_reader(reader) == RecordResult::RECORDED);
    const auto records = core.load_observations();
    assert(records.size() == 3 && core.next_sequence() == 4);
    const std::vector<std::string> expected{"999000000000001", "040000000000002", "999000000000001"};
    for (std::size_t i = 0; i < records.size(); ++i) {
        assert(records[i].sequence == i + 1 && records[i].chip_id.value == expected[i]);
        assert(records[i].clock_status == ClockStatus::UNKNOWN && !records[i].observed_at_epoch_ms);
        std::size_t consumed = 0;
        const auto encoded = ble::encode_record(records[i]);
        const auto decoded = ble::decode_record(encoded, consumed);
        assert(decoded && consumed == encoded.size() && decoded->chip_id.value == expected[i]);
    }
    // Persisted across a reconstructed adapter stack.
    PersistentIdentity reloaded_id(id); PersistentObservations reloaded_log(log);
    NodeIdentityManager reloaded_identity(reloaded_id, mode, random, crypto, time);
    Core reboot(clock, reloaded_log, reloaded_log, reloaded_identity, random);
    assert(reboot.initialize() && reboot.observation_count() == 3 && reboot.next_sequence() == 4);

    // Storage full: distinct valid reads until the fixed capacity, then rejected.
    std::uint64_t national = 100;
    while (reboot.observation_count() < reloaded_log.capacity()) {
        source.add(make_frame(999, national++));
        assert(reboot.poll_reader(reader) == RecordResult::RECORDED);
    }
    source.add(make_frame(999, national));
    assert(reboot.poll_reader(reader) == RecordResult::REJECTED_FULL);
    assert(reboot.observation_count() == reloaded_log.capacity() && !reboot.poll_reader(reader));
}
} // namespace

int main() {
    registry_and_pins();
    decoding();
    streaming();
    capture();
    std::cout << "uart rfid reader passed\n";
}
