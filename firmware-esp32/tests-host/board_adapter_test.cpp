#include "miezmerker/persistent_state.hpp"
#include "miezmerker/gatt_endpoint.hpp"
#include "miezmerker/memory_stores.hpp"
#include <cassert>
#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <vector>
#include <iostream>
using namespace miezmerker;
using namespace miezmerker::esp32;
using namespace miezmerker::ble;
using namespace miezmerker::ble_gatt;
namespace {
// GCC 15 -Warray-bounds false positive: growing an 8-byte initializer-list
// vector with insert(). Build each envelope fragment with one allocation.
template <typename Iterator>
std::vector<std::uint8_t> fragment_with(std::initializer_list<std::uint8_t> header, Iterator first, Iterator last) {
    std::vector<std::uint8_t> out(header.size() + static_cast<std::size_t>(std::distance(first, last)));
    std::copy(first, last, std::copy(header.begin(), header.end(), out.begin()));
    return out;
}
// Durable cells model atomic old/new NVS blobs, including ambiguous failures.
struct Cell : AtomicBlob {
    Bytes data;
    unsigned writes{0};
    bool fail_before{false}, fail_after{false}, read_error{false};
    BlobResult read(Bytes& out) override {
        if (read_error) return BlobResult::error;
        if (data.empty()) return BlobResult::missing;
        out = data; return BlobResult::loaded;
    }
    bool replace(const Bytes& value) override {
        ++writes;
        if (fail_before) { fail_before = false; return false; }
        data = value;
        if (fail_after) { fail_after = false; return false; }
        return true;
    }
};
struct Physical : ClaimMode { bool active() const override { return true; } };
struct Time : ClaimClock { std::uint64_t epoch_ms() const override { return 0; } };
struct FakeCrypto : NodeCrypto {
    unsigned counter{0};
    VerifiedClaim claim;
    bool generate_keypair(std::span<std::byte, 65> pub, std::span<std::byte, 32> priv) override {
        std::fill(pub.begin(), pub.end(), static_cast<std::byte>(++counter)); pub[0] = std::byte{4};
        std::fill(priv.begin(), priv.end(), static_cast<std::byte>(counter)); return true;
    }
    bool sign(std::span<const std::byte, 32>, std::span<const std::byte>, std::span<std::byte, 64>) override { return false; }
    bool verify_claim(const std::string& receipt, VerifiedClaim& out) override { out = claim; return receipt == "fixture-receipt"; }
};
struct Boot {
    PersistentIdentity store;
    PersistentObservations observations;
    NodeIdentityManager identity;
    Core core;
    Boot(Cell& id, Cell& log, ManualClock& clock, Physical& mode, FixedRandomSource& random, FakeCrypto& crypto, Time& time)
        : store(id), observations(log), identity(store, mode, random, crypto, time),
          core(clock, observations, observations, identity, random, CoreConfig{0}) {}
    void claim(FakeCrypto& crypto) {
        crypto.claim = {identity.identity().node_id, identity.identity().public_key, "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "Test", ""};
        crypto.claim.bowl_number = 4711; crypto.claim.display_name = "der gelbe";
        assert(identity.apply_claim("fixture-receipt"));
    }
};
void legacy_identity_load() {
    Cell id, log; ManualClock clock; Physical mode; Time time; FixedRandomSource random{42}; FakeCrypto crypto;
    Boot first(id, log, clock, mode, random, crypto, time);
    assert(first.core.initialize());
    const auto uuid = first.identity.identity().node_id;
    const auto key = first.identity.identity().private_key;
    // Pre-#178 record: no v2 trailer. Keep the original record and its CRC envelope.
    assert(id.data.size() > 11);
    id.data.erase(id.data.end()-11, id.data.end()-4);
    std::uint32_t crc = 0xffffffff;
    for (std::size_t i = 0; i < id.data.size()-4; ++i) {
        crc ^= id.data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
    }
    crc = ~crc;
    for (unsigned i = 0; i < 4; ++i) id.data[id.data.size()-4+i] = static_cast<std::uint8_t>(crc >> (8*i));
    Boot upgraded(id, log, clock, mode, random, crypto, time);
    assert(upgraded.core.initialize());
    assert(upgraded.identity.identity().node_id == uuid && upgraded.identity.identity().private_key == key);
    assert(upgraded.identity.identity().bowl_number == 0 && upgraded.identity.advertising_name() == "MM-unregistriert");
}

void persistence() {
    Cell id, log; ManualClock clock; Physical mode; Time time; FixedRandomSource random{42}; FakeCrypto crypto;
    Boot first(id, log, clock, mode, random, crypto, time);
    assert(first.core.initialize()); first.claim(crypto);
    const auto node = first.core.node_id();
    const auto incarnation_node = first.identity.identity().node_id;
    const auto key = first.identity.identity().private_key;
    assert(first.core.record_chip_read("SYNTHETIC-MM-1") == RecordResult::RECORDED);
    const auto original = encode_record(first.core.load_observations().front());
    Boot reboot(id, log, clock, mode, random, crypto, time);
    assert(reboot.core.initialize());
    assert(reboot.identity.advertising_name() == "MM-4711-der-gelbe");
    assert(reboot.core.node_id() == node && reboot.identity.identity().private_key == key);
    assert(reboot.identity.identity().node_id == incarnation_node);
    assert(reboot.core.next_sequence() == 2 && encode_record(reboot.core.load_observations().front()) == original);
    assert(!reboot.core.load_observations().front().observed_at_epoch_ms);
    assert(!reboot.core.set_ack_watermark(2));
    assert(reboot.core.set_ack_watermark(1));
    assert(reboot.core.compact_acked());
    Boot compacted(id, log, clock, mode, random, crypto, time);
    assert(compacted.core.initialize() && compacted.core.ack_watermark() == 1);
    assert(compacted.core.observation_count() == 0 && compacted.core.next_sequence() == 2);
    assert(compacted.core.set_ack_watermark(1));
    assert(compacted.core.record_chip_read("SYNTHETIC-MM-2") == RecordResult::RECORDED);
    assert(compacted.core.load_observations().front().sequence == 2);
    // Reset journal survives failed log cleanup and rotates keys only once.
    log.fail_before = true;
    assert(!compacted.core.factory_reset());
    NodeIdentity pending; assert(compacted.store.load(pending) == NodeIdentityLoadResult::loaded);
    assert(pending.observations->reset_pending && pending.private_key != key);
    Boot resumed(id, log, clock, mode, random, crypto, time);
    assert(resumed.core.initialize());
    assert(resumed.identity.identity().private_key == pending.private_key);
    assert(resumed.core.node_id() != node && resumed.core.observation_count() == 0 && resumed.core.ack_watermark() == 0);
    assert(resumed.core.next_sequence() == 1);
    // Checksums and I/O errors never turn an existing identity into "first boot".
    id.data[10] ^= 1;
    Boot corrupted(id, log, clock, mode, random, crypto, time);
    const auto saved = id.data;
    assert(!corrupted.core.initialize() && id.data == saved);
}
void interruption() {
    for (bool identity_failure : {false, true}) for (bool committed : {false, true}) {
        Cell id, log; ManualClock clock; Physical mode; Time time; FixedRandomSource random{3}; FakeCrypto crypto;
        Boot first(id, log, clock, mode, random, crypto, time); assert(first.core.initialize()); first.claim(crypto);
        assert(first.core.record_chip_read("old") == RecordResult::RECORDED);
        auto& cell = identity_failure ? id : log;
        if (committed) cell.fail_after = true; else cell.fail_before = true;
        assert(first.core.record_chip_read("interrupted") != RecordResult::RECORDED);
        Boot reboot(id, log, clock, mode, random, crypto, time); assert(reboot.core.initialize());
        assert(reboot.core.load_observations().front().chip_id.value == "old");
        const auto next = reboot.core.next_sequence();
        assert(reboot.core.record_chip_read("after") == RecordResult::RECORDED);
        const auto records = reboot.core.load_observations();
        assert(records.back().sequence == next && next > records.front().sequence);
        for (std::size_t i = 1; i < records.size(); ++i) assert(records[i].sequence > records[i-1].sequence);
    }
    for (bool committed : {false, true}) {
        Cell id, log; ManualClock clock; Physical mode; Time time; FixedRandomSource random{9}; FakeCrypto crypto;
        Boot first(id, log, clock, mode, random, crypto, time); assert(first.core.initialize()); first.claim(crypto);
        assert(first.core.record_chip_read("one") == RecordResult::RECORDED);
        assert(first.core.record_chip_read("two") == RecordResult::RECORDED);
        if (committed) log.fail_after = true; else log.fail_before = true;
        assert(!first.core.set_ack_watermark(1));
        assert(!first.core.set_ack_watermark(2)); // Failure latch prevents stale overwrite.
        Boot reboot(id, log, clock, mode, random, crypto, time); assert(reboot.core.initialize());
        assert(reboot.core.ack_watermark() == (committed ? 1U : 0U));
        assert(reboot.core.observation_count() == 2);
        assert(!reboot.core.set_ack_watermark(3));
        assert(reboot.core.set_ack_watermark(1));
        if (committed) log.fail_after = true; else log.fail_before = true;
        assert(!reboot.core.compact_acked());
        Boot after_prune(id, log, clock, mode, random, crypto, time); assert(after_prune.core.initialize());
        assert(after_prune.core.load_observations().back().chip_id.value == "two");
        assert(after_prune.core.ack_watermark() == 1);
        assert(after_prune.core.observation_count() == (committed ? 1U : 2U));
        assert(after_prune.core.compact_acked()); // Retry after reboot, even with no new ACK.
        assert(after_prune.core.observation_count() == 1);
        const auto writes = log.writes;
        assert(after_prune.core.compact_acked() && log.writes == writes);
    }
}
void exhaustion() {
    Cell id, log; ManualClock clock; Physical mode; Time time; FixedRandomSource random{7}; FakeCrypto crypto;
    Boot boot(id, log, clock, mode, random, crypto, time); assert(boot.core.initialize()); boot.claim(crypto);
    for (unsigned i = 0; i < PersistentObservations::kCapacity; ++i)
        assert(boot.core.record_chip_read(std::to_string(i)) == RecordResult::RECORDED);
    const auto before = log.data;
    assert(boot.core.record_chip_read("extra") == RecordResult::REJECTED_FULL);
    assert(log.data == before);
    Boot reboot(id, log, clock, mode, random, crypto, time); assert(reboot.core.initialize());
    assert(reboot.core.observation_count() == PersistentObservations::kCapacity);
    assert(reboot.core.next_sequence() == PersistentObservations::kCapacity + 1);
    // Fill -> sync -> prune -> reboot -> refill repeatedly. The actual NVS
    // adapter has 128 slots (CoreConfig's 2000 is the duplicate window in ms).
    const auto full_bytes = log.data.size();
    for (unsigned cycle = 0; cycle < 3; ++cycle) {
        Boot visit(id, log, clock, mode, random, crypto, time); assert(visit.core.initialize());
        const auto last = visit.core.next_sequence() - 1;
        assert(visit.observations.status() == StoreStatus::FULL);
        assert(visit.core.set_ack_watermark(last));
        // Disconnect/reboot between ACK and COMPACT.
        Boot retry(id, log, clock, mode, random, crypto, time); assert(retry.core.initialize());
        assert(retry.core.ack_watermark() == last);
        assert(retry.core.compact_acked());
        assert(log.data.size() == 26 && log.data.size() < full_bytes);
        assert(retry.core.observation_count() == 0 && retry.observations.status() == StoreStatus::OK);
        const auto writes = log.writes;
        assert(retry.core.compact_acked() && retry.core.set_ack_watermark(last));
        assert(log.writes == writes); // No write amplification on empty retries.
        Boot refill(id, log, clock, mode, random, crypto, time); assert(refill.core.initialize());
        for (unsigned i = 0; i < PersistentObservations::kCapacity; ++i) {
            assert(refill.core.record_chip_read(std::to_string(i)) == RecordResult::RECORDED);
            if (i + 1 == PersistentObservations::kCapacity * 9 / 10)
                assert(refill.observations.status() == StoreStatus::NEARLY_FULL);
        }
        assert(refill.core.load_observations().front().sequence == last + 1);
        assert(log.data.size() == full_bytes);
        assert(refill.core.record_chip_read("extra") == RecordResult::REJECTED_FULL);
    }
    log.data.back() ^= 1;
    Boot damaged(id, log, clock, mode, random, crypto, time); assert(!damaged.core.initialize());
}
struct Auth : SyncAuthorizer {
    bool pending{false}, allowed{false};
    bool begin(std::array<std::uint8_t, 32>& out) override { allowed = false; pending = true; out.fill(5); return true; }
    bool authorize(const std::string& token, const std::array<std::uint8_t, 64>&, std::int64_t now) override {
        allowed = pending && token == "test" && now > 0; pending = false; return allowed;
    }
    bool can_sync(std::int64_t now) const override { return allowed && now > 0; }
    void disconnect() override { pending = allowed = false; }
};
struct Rtc : RtcControl { bool set_corrected_epoch_ms(std::uint64_t) override { return false; } };
struct Signer : NodeSigner { bool sign_session(const std::array<std::uint8_t, 32>&, std::array<std::uint8_t, 64>&) override { return false; } };
void endpoint() {
    Cell id, log; ManualClock clock; Physical mode; Time time; FixedRandomSource random{11}; FakeCrypto crypto;
    Boot boot(id, log, clock, mode, random, crypto, time); assert(boot.core.initialize()); boot.claim(crypto);
    NodeIdentity claimed = boot.identity.identity();
    claimed.organization_id = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    claimed.organization_name = std::string(255, 'n'); claimed.claim_receipt = "test-only";
    for (unsigned i = 0; i < 300; ++i) claimed.public_contact += "\xe7\x8c\xab";
    claimed.observations->claim_state = ClaimState::CLAIMED;
    assert(boot.store.save(claimed) && boot.core.refresh_identity());
    NodeIdentity reloaded; assert(boot.store.load(reloaded) == NodeIdentityLoadResult::loaded);
    assert(reloaded.organization_name == claimed.organization_name && reloaded.public_contact == claimed.public_contact);
    for (int i = 0; i < 4; ++i) assert(boot.core.record_chip_read(std::string(64, static_cast<char>('a' + i))) == RecordResult::RECORDED);
    Auth auth; Rtc rtc; Signer signer; OwnerMetadata owner;
    owner.organization_id = claimed.organization_id;
    owner.organization_slug = std::string(128, 's');
    owner.organization_name = std::string(127, 'n') + "\xe7\x8c\xab";
    owner.public_contact = std::string(190, 'c') + "\xe7\x8c\xab" + std::string(63, 'c');
    SyncServer sync(boot.core, auth, rtc, signer); GattRouter router(sync, owner); GattEndpoint transport(router, sync);
    router.set_node_identity(&boot.identity);
    auto metadata = [&](const std::string& org, std::uint32_t number, const std::string& name) {
        std::vector<std::uint8_t> p;
        for (auto v : boot.identity.identity().node_id) p.push_back(static_cast<std::uint8_t>(v));
        const auto organization = NodeId::parse(org).value();
        p.insert(p.end(), organization.bytes.begin(), organization.bytes.end());
        for (unsigned i = 0; i < 4; ++i) p.push_back(static_cast<std::uint8_t>(number >> (8*i)));
        p.insert(p.end(), name.begin(), name.end());
        return encode_frame({1, Opcode::MetadataRequest, p});
    };
    const auto update = metadata(claimed.organization_id, 4711, "updated");
    transport.connect();
    assert(transport.write(Characteristic::Batch, update, 517, 1, 1) == AccessResult::unauthorized);
    auto rejected = decode_frame(router.handle_frame(update, 1));
    assert(rejected && rejected->opcode == Opcode::Error);
    assert(boot.identity.advertising_name() == "MM-4711-der-gelbe");
    assert(transport.read(Characteristic::Owner, false, 1, 1) == AccessResult::ok);
    const auto public_owner_frame = decode_frame(transport.value(Characteristic::Owner));
    assert(public_owner_frame && public_owner_frame->opcode == Opcode::OwnerResponse);
    const auto public_owner = decode_owner_response(public_owner_frame->payload);
    assert(public_owner && public_owner->organization_id == claimed.organization_id);
    assert(public_owner->organization_slug == owner.organization_slug);
    assert(public_owner->organization_name == std::string(127, 'n'));
    assert(public_owner->public_contact == std::string(190, 'c'));
    assert(transport.value(Characteristic::Owner).size() <= 512);
    // Public hints may be shortened; the signed/persisted owner remains intact.
    assert(owner.organization_name.size() == 130 && owner.public_contact.size() == 256);
    assert(transport.read(Characteristic::Status, false, 1, 1) == AccessResult::unauthorized);
    assert(transport.write(Characteristic::Ack, encode_frame({1, Opcode::AckRequest, encode_ack_request(4)}), 23, 2, 1) == AccessResult::unauthorized);
    assert(transport.read(Characteristic::Challenge, false, 3, 1) == AccessResult::ok);
    const auto challenge = transport.value(Characteristic::Challenge);
    assert(transport.read(Characteristic::Challenge, true, 4, 1) == AccessResult::ok && challenge == transport.value(Characteristic::Challenge));
    const auto credential = encode_frame({1, Opcode::AuthRequest, encode_auth_request({"test", {}})});
    assert(transport.write(Characteristic::ClaimReceipt, credential, 23, 5, 1) == AccessResult::invalid);
    assert(transport.write(Characteristic::Auth, credential, 185, 6, 1) == AccessResult::ok);
    assert(transport.read(Characteristic::Status, false, 7, 1) == AccessResult::ok);
    assert(transport.write(Characteristic::Batch, metadata("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", 4711, "foreign"), 517, 7, 1) == AccessResult::ok);
    assert(decode_frame(transport.value(Characteristic::Batch))->opcode == Opcode::Error);
    assert(boot.identity.advertising_name() == "MM-4711-der-gelbe");
    assert(transport.write(Characteristic::Batch, metadata(claimed.organization_id, 4712, "renumber"), 517, 7, 1) == AccessResult::ok);
    assert(decode_frame(transport.value(Characteristic::Batch))->opcode == Opcode::Error);
    // An interrupted fragmented transfer changes neither identity nor observations.
    std::vector<std::uint8_t> start{0x50, 0x4d, 1, 1,
        static_cast<std::uint8_t>(update.size()), 0, 0, 0};
    start.insert(start.end(), update.begin(), update.begin()+12);
    assert(router.handle_frame(start, 1).empty());
    assert(boot.identity.advertising_name() == "MM-4711-der-gelbe");
    // A new challenge also invalidates partial metadata, even if a new
    // authorization later permits another request on this connection.
    assert(decode_frame(router.handle_frame(encode_frame({1, Opcode::ChallengeRequest, {}}), 1))->opcode == Opcode::ChallengeResponse);
    auth.allowed = true;
    const auto continuation = fragment_with({0x50, 0x4d, 1, 0,
        static_cast<std::uint8_t>(update.size()), 0, 12, 0}, update.begin()+12, update.begin()+24);
    assert(decode_frame(router.handle_frame(continuation, 1))->opcode == Opcode::Error);
    router.disconnect();
    assert(decode_frame(router.handle_frame(start, 1))->opcode == Opcode::Error);
    auth.allowed = true;
    for (std::size_t offset = 0; offset < update.size(); offset += 12) {
        const auto chunk = fragment_with({0x50, 0x4d, 1, static_cast<std::uint8_t>(offset == 0),
            static_cast<std::uint8_t>(update.size()), 0, static_cast<std::uint8_t>(offset), 0},
            update.begin()+offset, update.begin()+std::min(offset+12, update.size()));
        const auto response = router.handle_frame(chunk, 1);
        if (offset + 12 < update.size()) assert(response.empty());
        else assert(decode_frame(response)->opcode == Opcode::MetadataResponse);
    }
    assert(boot.identity.advertising_name() == "MM-4711-updated");
    NodeIdentity persisted; assert(boot.store.load(persisted) == NodeIdentityLoadResult::loaded);
    assert(persisted.bowl_number == 4711 && persisted.display_name == "updated");
    assert(boot.core.observation_count() == 4);
    // Idempotent delivery performs no persistent write.
    id.fail_before = true;
    assert(boot.identity.apply_metadata(persisted.node_id, persisted.organization_id, 4711, "updated"));
    id.fail_before = true;
    assert(!boot.identity.apply_metadata(persisted.node_id, persisted.organization_id, 4711, "not committed"));
    assert(boot.identity.advertising_name() == "MM-4711-updated");
    id.fail_before = false; id.fail_after = true;
    assert(!boot.identity.apply_metadata(persisted.node_id, persisted.organization_id, 4711, "committed"));
    assert(boot.store.load(persisted) == NodeIdentityLoadResult::loaded && persisted.display_name == "committed");
    assert(boot.identity.apply_metadata(persisted.node_id, persisted.organization_id, 4711, "committed"));
    assert(boot.identity.advertising_name() == "MM-4711-committed");
    std::uint64_t tick = 8;
    for (unsigned mtu : {23U, 185U, 277U, 517U, 1000U}) {
        assert(transport.write(Characteristic::Batch, encode_frame({1, Opcode::BatchRequest, encode_batch_request({1, 64})}), mtu, tick++, 1) == AccessResult::ok);
        const auto& value = transport.value(Characteristic::Batch);
        assert(value.size() <= 512);
        if (mtu >= 185) assert(value.size() <= std::min(mtu, 517U) - 3);
        assert(transport.read(Characteristic::Batch, true, tick++, 1) == AccessResult::ok);
    }
    // Re-check authority even for a cached long-read continuation.
    assert(transport.read(Characteristic::Batch, true, tick++, 0) == AccessResult::unauthorized);
    assert(transport.read(Characteristic::Challenge, false, tick++, 1) == AccessResult::ok);
    assert(transport.read(Characteristic::Batch, true, tick++, 1) == AccessResult::unauthorized);
    transport.disconnect(); transport.connect();
    assert(transport.read(Characteristic::Auth, false, tick++, 1) == AccessResult::unavailable);
    assert(transport.read(Characteristic::Status, false, tick++, 1) == AccessResult::unauthorized);
    assert(transport.write(Characteristic::Batch, {0x4d,0x4d,1,1,70,0,0,0,1}, 23, tick++, 1) == AccessResult::unauthorized);
    assert(transport.read(Characteristic::Challenge, false, tick++, 1) == AccessResult::ok);
    assert(transport.write(Characteristic::Auth, credential, 185, tick++, 1) == AccessResult::ok);
    assert(transport.read(Characteristic::Status, false, tick + 10001, 1) == AccessResult::unauthorized);
}
}
int main() { legacy_identity_load(); persistence(); interruption(); exhaustion(); endpoint(); std::cout << "board persistence and GATT adapter regression passed\n"; }
