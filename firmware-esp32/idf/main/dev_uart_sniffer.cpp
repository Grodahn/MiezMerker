#include "dev_uart_sniffer.hpp"
#include "miezmerker/dev_uart_diag.hpp"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace miezmerker::esp32 {
namespace {
using namespace uart_diag;
constexpr auto tag = "uart-diag";
constexpr uart_port_t port = UART_NUM_1; // UART0 stays unused; console is USB-Serial-JTAG.
constexpr int rx_pin = CONFIG_MM_DEV_UART_DIAG_RX_PIN;
static_assert(rx_pin >= 0 && rx_pin <= 10 && rx_pin != 2 && rx_pin != 8 && rx_pin != 9,
    "UART diagnostic RX pin conflicts with board strapping/BOOT/USB/flash pins");
#if CONFIG_MM_DEV_GPIO_RFID
static_assert(rx_pin != CONFIG_MM_DEV_GPIO_RFID_PIN, "UART diagnostic RX pin conflicts with the GPIO RFID mock button");
#endif
#if CONFIG_MM_DEV_UART_DIAG_PARITY_EVEN
constexpr auto parity = UART_PARITY_EVEN; constexpr char parity_name = 'E'; constexpr int parity_bits = 1;
#elif CONFIG_MM_DEV_UART_DIAG_PARITY_ODD
constexpr auto parity = UART_PARITY_ODD; constexpr char parity_name = 'O'; constexpr int parity_bits = 1;
#else
constexpr auto parity = UART_PARITY_DISABLE; constexpr char parity_name = 'N'; constexpr int parity_bits = 0;
#endif
#if CONFIG_MM_DEV_UART_DIAG_STOP_BITS_2
constexpr auto stop_bits = UART_STOP_BITS_2; constexpr int stop_count = 2;
#else
constexpr auto stop_bits = UART_STOP_BITS_1; constexpr int stop_count = 1;
#endif
constexpr int baud = CONFIG_MM_DEV_UART_DIAG_BAUD;
constexpr std::uint64_t gap_us = static_cast<std::uint64_t>(CONFIG_MM_DEV_UART_DIAG_FRAME_GAP_MS) * 1000;
constexpr std::uint64_t char_us = (1000000ULL * (1 + 8 + parity_bits + stop_count) + baud - 1) / baud;
static_assert(gap_us >= 4 * char_us, "Frame gap must cover at least four characters at this baud rate");
constexpr int rx_buffer_bytes = 1024;  // Bounded driver ring buffer (> 128-byte HW FIFO).
constexpr int event_queue_length = 16;
constexpr std::uint8_t rx_timeout_symbols = 3; // RX timeout event after ~3 idle characters.
constexpr std::uint64_t stats_interval_us = 10ULL * 1000 * 1000;

QueueHandle_t events = nullptr;

struct LogSink final : FrameSink {
    DumpLimiter limiter{CONFIG_MM_DEV_UART_DIAG_MAX_FRAMES_PER_SEC};
    void frame(const Frame& frame) override {
        if (!limiter.allow(frame.end_us)) return;
        const auto line = format_frame(frame, limiter.take_suppressed());
        ESP_LOGI(tag, "%s", line.c_str());
    }
};

std::uint64_t now_us() { return static_cast<std::uint64_t>(esp_timer_get_time()); }

void log_stats(const FrameAssembler& assembler, const LogSink& sink) {
    const auto line = format_stats(assembler.stats(), sink.limiter.suppressed_total());
    // Idle TTL UART reads HIGH; a persistent LOW/break hints at inverted or RS-232 levels.
    ESP_LOGI(tag, "stats rx=GPIO%d %d 8%c%d level=%d %s", rx_pin, baud, parity_name, stop_count,
        gpio_get_level(static_cast<gpio_num_t>(rx_pin)), line.c_str());
}

void sniffer_task(void*) {
    FrameAssembler assembler(gap_us);
    LogSink sink;
    std::array<std::uint8_t, 128> chunk{};
    std::uint64_t next_stats = now_us() + stats_interval_us;
    // Wake at least every half gap so frames close promptly without busy polling.
    const TickType_t wait = std::max<TickType_t>(1, pdMS_TO_TICKS(CONFIG_MM_DEV_UART_DIAG_FRAME_GAP_MS / 2));
    for (;;) {
        uart_event_t event{};
        const bool received = xQueueReceive(events, &event, wait) == pdTRUE;
        const auto now = now_us();
        if (received) {
            switch (event.type) {
            case UART_DATA: {
                std::size_t remaining = event.size;
                while (remaining != 0) {
                    const auto request = static_cast<std::uint32_t>(std::min(remaining, chunk.size()));
                    const int read = uart_read_bytes(port, chunk.data(), request, 0);
                    if (read <= 0) break;
                    assembler.feed(std::span<const std::uint8_t>(chunk.data(), static_cast<std::size_t>(read)), now, sink);
                    remaining -= static_cast<std::size_t>(read);
                }
                break;
            }
            case UART_FIFO_OVF:
            case UART_BUFFER_FULL:
                // Bytes were lost: mark it and resynchronize, as the IDF driver requires.
                assembler.error(LineError::overflow, now, sink);
                uart_flush_input(port);
                xQueueReset(events);
                break;
            case UART_FRAME_ERR: assembler.error(LineError::framing, now, sink); break;
            case UART_PARITY_ERR: assembler.error(LineError::parity, now, sink); break;
            case UART_BREAK: assembler.error(LineError::line_break, now, sink); break;
            default: break;
            }
        }
        assembler.poll(now, sink);
        if (now >= next_stats) {
            log_stats(assembler, sink);
            next_stats = now + stats_interval_us;
        }
    }
}
} // namespace

void start_dev_uart_sniffer() {
    uart_config_t config{};
    config.baud_rate = baud;
    config.data_bits = UART_DATA_8_BITS;
    config.parity = parity;
    config.stop_bits = stop_bits;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;
    // Receive only: no TX buffer and no TX pin, so nothing is ever sent to the reader.
    ESP_ERROR_CHECK(uart_driver_install(port, rx_buffer_bytes, 0, event_queue_length, &events, 0));
    ESP_ERROR_CHECK(uart_param_config(port, &config));
    ESP_ERROR_CHECK(uart_set_pin(port, UART_PIN_NO_CHANGE, rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(gpio_pullup_en(static_cast<gpio_num_t>(rx_pin)));
    ESP_ERROR_CHECK(uart_set_rx_timeout(port, rx_timeout_symbols));
    // Low priority (same as app_main); blocks on the driver queue, never on Core/BLE state.
    if (xTaskCreate(sniffer_task, "mm_uart_diag", 4096, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        ESP_LOGE(tag, "sniffer task creation failed; diagnostics disabled");
        return;
    }
    ESP_LOGW(tag, "DEVELOPMENT raw UART diagnostics: UART1 RX=GPIO%d %d 8%c%d gap=%dms max=%d/s; "
        "receive-only, no Core/BLE path; frames may contain real chip IDs - keep logs private",
        rx_pin, baud, parity_name, stop_count, CONFIG_MM_DEV_UART_DIAG_FRAME_GAP_MS,
        CONFIG_MM_DEV_UART_DIAG_MAX_FRAMES_PER_SEC);
}
} // namespace miezmerker::esp32
