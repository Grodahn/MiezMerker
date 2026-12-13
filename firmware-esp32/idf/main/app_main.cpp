#include "board.hpp"
#include "build_id.hpp"
#include "nimble_peripheral.hpp"
#include "miezmerker/esp32_composition.hpp"
#include "miezmerker/node_time_verify.hpp"
#include "sdkconfig.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "bootloader_random.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "psa/crypto.h"
#include "nvs_flash.h"
#include "freertos/task.h"
#if CONFIG_MM_DEV_GPIO_RFID
#include "miezmerker/dev_button_reader.hpp"
namespace {
constexpr auto mock_pin = static_cast<gpio_num_t>(CONFIG_MM_DEV_GPIO_RFID_PIN);
static_assert(CONFIG_MM_DEV_GPIO_RFID_PIN >= 0 && CONFIG_MM_DEV_GPIO_RFID_PIN <= 10
    && CONFIG_MM_DEV_GPIO_RFID_PIN != 2 && CONFIG_MM_DEV_GPIO_RFID_PIN != 8
    && CONFIG_MM_DEV_GPIO_RFID_PIN != 9, "Mock pin conflicts with board reserved pins");
class GpioButton final : public miezmerker::esp32::ButtonInput {
public:
    bool high() const override { return gpio_get_level(mock_pin) != 0; }
};
}
#endif
#if CONFIG_MM_DEV_UART_DIAG
#include "dev_uart_sniffer.hpp"
#endif
#if CONFIG_MM_RFID_UART_READER
#include "rfid_uart1.hpp"
namespace {
namespace rfid = miezmerker::esp32::rfid;
// Explicit module type -> decoder/UART profile; unknown IDs fail closed at compile time.
static_assert(rfid::is_registered_module(CONFIG_MM_RFID_MODULE_ID),
    "CONFIG_MM_RFID_MODULE_ID is not a registered module type (hardware/rfid-modules)");
constexpr const rfid::ModuleProfile& rfid_module = *rfid::find_module(CONFIG_MM_RFID_MODULE_ID);
static_assert(rfid_module.decoder == rfid::DecoderProfile::fdxb_ascii_hex_30,
    "Module decoder profile is not supported by this firmware");
#if CONFIG_MM_DEV_GPIO_RFID
constexpr int rfid_dev_button_pin = CONFIG_MM_DEV_GPIO_RFID_PIN;
#else
constexpr int rfid_dev_button_pin = -1;
#endif
#if CONFIG_MM_DEV_UART_DIAG
constexpr bool rfid_uart_diag = true;
#else
constexpr bool rfid_uart_diag = false;
#endif
static_assert(rfid::check_rx_pin(CONFIG_MM_RFID_UART_RX_PIN, rfid_dev_button_pin, rfid_uart_diag) == rfid::PinCheck::ok,
    "RFID UART RX pin conflicts with reserved board pins, the GPIO RFID button or UART diagnostics");
constexpr char parity_letter(rfid::Parity parity) {
    return parity == rfid::Parity::even ? 'E' : parity == rfid::Parity::odd ? 'O' : 'N';
}
bool rfid_stats_changed(const rfid::StreamStats& a, const rfid::StreamStats& b) {
    return a.frames_ok != b.frames_ok || a.rejected() != b.rejected() || a.discarded_bytes != b.discarded_bytes
        || a.line_errors != b.line_errors || a.overflows != b.overflows;
}
}
#endif
#include <charconv>
#include <cstdio>

using namespace miezmerker;
using namespace miezmerker::esp32;
namespace {
constexpr auto tag = "miezmerker";
void require(bool ok, const char* operation) {
    if (!ok) { ESP_LOGE(tag, "%s failed; no erase/reprovisioning", operation); ESP_ERROR_CHECK(ESP_FAIL); }
}
void status(Core& core, const NodeIdentity& identity) {
    std::array<unsigned char, 32> fingerprint{}; std::size_t length = 0;
    require(psa_hash_compute(PSA_ALG_SHA_256, reinterpret_cast<const unsigned char*>(identity.public_key.data()),
        identity.public_key.size(), fingerprint.data(), fingerprint.size(), &length) == PSA_SUCCESS, "fingerprint");
    char key_id[17];
    for (unsigned i = 0; i < 8; ++i) std::snprintf(key_id + 2*i, 3, "%02x", fingerprint[i]);
    ESP_LOGI(tag, "node=%s key_fingerprint=%s boot=%lu next=%llu stored=%u ack=%llu clock=UNKNOWN",
        core.node_id().to_string().c_str(), key_id, static_cast<unsigned long>(core.boot_counter()),
        static_cast<unsigned long long>(core.next_sequence()), static_cast<unsigned>(core.observation_count()),
        static_cast<unsigned long long>(core.ack_watermark()));
#if CONFIG_MM_DEV_SYNTHETIC_INPUT
    std::vector<std::uint8_t> records;
    for (const auto& observation : core.load_observations()) {
        const auto encoded = ble::encode_record(observation);
        records.insert(records.end(), encoded.begin(), encoded.end());
    }
    require(psa_hash_compute(PSA_ALG_SHA_256, records.data(), records.size(), fingerprint.data(), fingerprint.size(), &length)
        == PSA_SUCCESS, "observation digest");
    for (unsigned i = 0; i < 8; ++i) std::snprintf(key_id + 2*i, 3, "%02x", fingerprint[i]);
    ESP_LOGI(tag, "development immutable_log_digest=%s", key_id);
#endif
}
#if CONFIG_MM_DEV_SYNTHETIC_INPUT
void command(std::string_view line, Core& core, NodeIdentityManager& identity, BoardCrypto& crypto) {
    if (line == "status") { status(core, identity.identity()); return; }
    if (line == "crypto-test") {
        ESP_LOGI(tag, "isolated PSA/P-256/credential/claim vectors: %s (does not authorize GATT)",
            crypto_selftest(crypto, identity.identity()) ? "PASS" : "FAIL"); return;
    }
    if (line == "reboot") { ESP_LOGI(tag, "development normal reboot"); esp_restart(); }
    if (!line.starts_with("synthetic ")) { ESP_LOGW(tag, "commands: status | synthetic 1..16 | crypto-test | reboot"); return; }
    unsigned count = 0;
    const auto number = line.substr(10);
    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), count);
    if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size() || count < 1 || count > 16) {
        ESP_LOGW(tag, "synthetic count must be 1..16"); return;
    }
    for (unsigned i = 0; i < count; ++i) {
        const auto result = core.record_chip_read("SYNTHETIC-MM-" + std::to_string(core.next_sequence()));
        ESP_LOGI(tag, "synthetic capture result=%u", static_cast<unsigned>(result));
        if (result != RecordResult::RECORDED) break;
    }
    status(core, identity.identity());
}
#endif
}
extern "C" void app_main() {
    ESP_LOGI(tag, "app_main ESP32-C3 IDF=%s firmware=%s firmware_git=%s",
        esp_get_idf_version(), esp_app_get_description()->version, firmware_git);
    BoardClock clock;
    BoardRandom random;
    DirectClaimMode direct_claim;
    // Bootloader entropy is off before app_main. Enable it only while radio/ADC
    // are unused; the BLE controller supplies entropy after NimBLE starts.
    bootloader_random_enable();
    require(psa_crypto_init() == PSA_SUCCESS, "PSA crypto initialization");
    BoardCrypto crypto(clock);
    NvsBlob identity_blob("node_state"), observation_blob("observations");
    require(identity_blob.open() && observation_blob.open(), "persistent partitions");
    PersistentIdentity identity_store(identity_blob);
    PersistentObservations observations(observation_blob);
    NvsBlob evidence_blob("node_state", "time_v1");
    require(evidence_blob.open(), "time evidence storage");
    PersistentTimeEvidence evidence(evidence_blob);
    NodeIdentityManager identity(identity_store, direct_claim, random, crypto, clock);
    Core core(clock, observations, observations, identity, random, CoreConfig{2000, &evidence});
    require(miezmerker::esp32::initialize(core) && identity.ready(), "firmware-core initialization");
    require(crypto.keypair_valid(identity.identity()), "persisted keypair consistency");
    // Secure time bootstrap (#130): challenge-bound backend proofs only.
    // #154 connects the registration challenge/proof bridge to this manager.
    // Durable acceptance stays here; full evidence retrieval/ACK is #131.
    node_time::NodeTimeBootstrapManager time_bootstrap(
        clock, random, crypto, evidence, verify_time_proof, crypto.issuer());
    require(time_bootstrap.on_boot(core.node_id(), core.incarnation(), core.boot_counter()),
            "time bootstrap boot binding");
    clock.attach_bootstrap(&time_bootstrap);
    status(core, identity.identity());
    ESP_LOGI(tag, "security_time=%s issuer_pin=%s",
             to_string(time_bootstrap.state()).data(),
             crypto.pinned() ? "configured" : "missing");
#ifndef CONFIG_MM_FIELD_ALPHA_PHONE_CLOCK
    ESP_LOGW(tag,
             "trusted UTC requires backend-signed challenge-bound proof (#130); "
             "claim proof and offline authorization fail closed until BOUNDED");
#endif
    bootloader_random_disable();
    // Never copy the NimBLE example's automatic NVS erase on errors.
    ESP_ERROR_CHECK(nvs_flash_init());
    BoardAuthorizer authorizer(identity, crypto);
    BoardSigner signer(identity);
    ble::SyncConfig config;
    config.firmware_version = esp_app_get_description()->version;
    config.max_batch_records = 3; // Always <=512 B for an ATT long read.
    ble::SyncServer sync(core, authorizer, clock, signer, config);
    ble_gatt::OwnerMetadata owner{identity.identity().organization_id, "", identity.identity().organization_name, identity.identity().public_contact};
    ble_gatt::GattRouter router(sync, owner); router.set_node_identity(&identity);
    router.set_time_bootstrap(&time_bootstrap);
    router.set_time_evidence(&evidence);
#ifdef CONFIG_MM_FIELD_ALPHA_PHONE_CLOCK
    SessionPhoneClock alpha_clock(clock);
    clock.attach_alpha_phone_clock(&alpha_clock);
    router.set_alpha_phone_clock(&alpha_clock);
    ESP_LOGW(tag, "security_clock_policy=FIELD_ALPHA_PHONE_CLOCK: untrusted session phone time; clock manipulation bypasses credential expiry including ACK/COMPACT");
#else
    ESP_LOGI(tag, "security_clock_policy=SIGNED_BACKEND_TIME");
#endif
    ble_gatt::GattEndpoint endpoint(router, sync);
    auto mutex = xSemaphoreCreateRecursiveMutex(); require(mutex != nullptr, "state mutex");
    NimblePeripheral peripheral(router, endpoint, clock, mutex);
    peripheral.start();
#if CONFIG_MM_DEV_UART_DIAG
    start_dev_uart_sniffer(); // Own task; never touches Core, BLE or the state mutex.
#endif
#if CONFIG_MM_RFID_UART_READER
    // Polled non-blocking from this loop (bounded bytes per poll); no extra task.
    Uart1RfidSource rfid_source;
    const bool rfid_ready = rfid_source.start(rfid_module, CONFIG_MM_RFID_UART_RX_PIN);
    rfid::UartRfidReader rfid_reader(rfid_source);
    rfid::StreamStats rfid_logged{};
    // Configuration only; chip numbers and raw frames are never logged.
    ESP_LOGI(tag, "rfid module=%s decoder=%.*s uart=UART1 rx=GPIO%d %lu %u%c%u receive-only state=%s",
        CONFIG_MM_RFID_MODULE_ID, static_cast<int>(rfid_module.decoder_name.size()), rfid_module.decoder_name.data(),
        CONFIG_MM_RFID_UART_RX_PIN, static_cast<unsigned long>(rfid_module.uart.baud),
        static_cast<unsigned>(rfid_module.uart.data_bits), parity_letter(rfid_module.uart.parity),
        static_cast<unsigned>(rfid_module.uart.stop_bits), rfid_ready ? "ready" : "DISABLED");
#endif
    gpio_config_t button{};
    button.pin_bit_mask = 1ULL << GPIO_NUM_9; button.mode = GPIO_MODE_INPUT; button.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&button));
#if CONFIG_MM_DEV_SYNTHETIC_INPUT
    usb_serial_jtag_driver_config_t console{.tx_buffer_size = 2048, .rx_buffer_size = 256};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&console));
    ESP_LOGW(tag, "DEVELOPMENT synthetic input enabled: status | synthetic 1..16 | crypto-test | reboot");
    std::string line; bool overflow = false;
#endif
#if CONFIG_MM_DEV_GPIO_RFID
    gpio_config_t mock_button{};
    mock_button.pin_bit_mask = 1ULL << mock_pin;
    mock_button.mode = GPIO_MODE_INPUT;
    mock_button.pull_up_en = GPIO_PULLUP_ENABLE;
    mock_button.pull_down_en = GPIO_PULLDOWN_DISABLE;
    mock_button.intr_type = GPIO_INTR_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&mock_button));
    GpioButton mock_input;
    DevButtonReader mock_reader(mock_input, clock, random);
    ESP_LOGW(tag, "DEVELOPMENT RFID GPIO%d active LOW, pull-up, 50ms debounce; reads are not confirmed visits", mock_pin);
#endif
    std::uint64_t pressed_at = 0, reset_armed_until = 0, heartbeat = 0;
    bool released_once = false, old_claim = false;
    for (;;) {
        xSemaphoreTakeRecursive(mutex, portMAX_DELAY);
        const auto now = clock.monotonic_ms();
        const bool pressed = gpio_get_level(GPIO_NUM_9) == 0;
        if (!pressed) released_once = true; // BOOT during flashing never resets identity.
        if (released_once && pressed && !pressed_at) pressed_at = now;
        if (!pressed && pressed_at) {
            const auto held = now - pressed_at; pressed_at = 0;
            if (held >= 12000) {
                if (now < reset_armed_until) {
                    peripheral.close_session();
                    require(core.factory_reset(), "intentional physical factory reset");
                    esp_restart();
                }
                reset_armed_until = now + 30000;
                ESP_LOGW(tag, "factory reset ARMED for 30s; hold BOOT 12s and release again to confirm data/key loss");
            } else reset_armed_until = 0;
        }
#if CONFIG_MM_DEV_GPIO_RFID
        if (const auto result = core.poll_reader(mock_reader)) {
            ESP_LOGI(tag, "demo capture=%s claimed=%s clock=UNKNOWN attribution=UNCONFIRMED",
                to_string(*result).data(), identity.claimed() ? "yes" : "no");
        }
#endif
#if CONFIG_MM_RFID_UART_READER
        if (rfid_ready) {
            if (const auto result = core.poll_reader(rfid_reader)) {
                ESP_LOGI(tag, "rfid capture=%s claimed=%s clock=UNKNOWN",
                    to_string(*result).data(), identity.claimed() ? "yes" : "no");
            }
        }
#endif
        const bool claim = identity.in_claim_mode();
        if (old_claim != claim) { peripheral.refresh_advertisement(); old_claim = claim; }
#if CONFIG_MM_DEV_SYNTHETIC_INPUT
        std::uint8_t input[64];
        const int received = usb_serial_jtag_read_bytes(input, sizeof(input), 0);
        for (int i = 0; i < received; ++i) {
            if (input[i] == '\n') {
                if (!overflow && !line.empty()) command(line, core, identity, crypto);
                line.clear(); overflow = false;
            } else if (input[i] != '\r') {
                if (line.size() >= 48) overflow = true;
                else line += static_cast<char>(input[i]);
            }
        }
#endif
        if (now >= heartbeat) {
            ESP_LOGI(tag, "alive heap=%lu storage=%s fw=%s", static_cast<unsigned long>(esp_get_free_heap_size()),
                observations.healthy() ? "ready" : "error", firmware_git);
            heartbeat = now + 10000;
#if CONFIG_MM_RFID_UART_READER
            const auto& rfid_stats = rfid_reader.stats();
            if (rfid_stats_changed(rfid_stats, rfid_logged)) {
                ESP_LOGI(tag, "rfid frames=%llu rejected=%llu framing=%llu checksum=%llu character=%llu range=%llu "
                    "discarded=%llu line_errors=%llu overflows=%llu",
                    static_cast<unsigned long long>(rfid_stats.frames_ok), static_cast<unsigned long long>(rfid_stats.rejected()),
                    static_cast<unsigned long long>(rfid_stats.rejected_framing),
                    static_cast<unsigned long long>(rfid_stats.rejected_checksum),
                    static_cast<unsigned long long>(rfid_stats.rejected_character),
                    static_cast<unsigned long long>(rfid_stats.rejected_range),
                    static_cast<unsigned long long>(rfid_stats.discarded_bytes),
                    static_cast<unsigned long long>(rfid_stats.line_errors),
                    static_cast<unsigned long long>(rfid_stats.overflows));
                rfid_logged = rfid_stats;
            }
#endif
        }
        xSemaphoreGiveRecursive(mutex); vTaskDelay(pdMS_TO_TICKS(25));
    }
}
