#include "rfid_uart1.hpp"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"

namespace miezmerker::esp32 {
namespace {
constexpr auto tag = "rfid";
constexpr uart_port_t port = UART_NUM_1;  // UART0 unused; console is USB-Serial-JTAG.
// ~1 s at 9600 Bd (> 128-byte HW FIFO); a longer main-loop stall overflows,
// which is detected, flushed and counted instead of joining partial frames.
constexpr int rx_buffer_bytes = 1024;
constexpr int event_queue_length = 16;

uart_parity_t to_idf(rfid::Parity parity) {
    switch (parity) {
    case rfid::Parity::even: return UART_PARITY_EVEN;
    case rfid::Parity::odd: return UART_PARITY_ODD;
    case rfid::Parity::none: break;
    }
    return UART_PARITY_DISABLE;
}
} // namespace

bool Uart1RfidSource::start(const rfid::ModuleProfile& module, int rx_pin) {
    if (module.uart.data_bits != 8 || (module.uart.stop_bits != 1 && module.uart.stop_bits != 2)) {
        ESP_LOGE(tag, "unsupported UART format for module %.*s; reader disabled",
                 static_cast<int>(module.module_id.size()), module.module_id.data());
        return false;
    }
    uart_config_t config{};
    config.baud_rate = static_cast<int>(module.uart.baud);
    config.data_bits = UART_DATA_8_BITS;
    config.parity = to_idf(module.uart.parity);
    config.stop_bits = module.uart.stop_bits == 2 ? UART_STOP_BITS_2 : UART_STOP_BITS_1;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;
    // Receive only: no TX buffer and no TX pin; nothing is ever sent to the module.
    QueueHandle_t events = nullptr;
    esp_err_t error = uart_driver_install(port, rx_buffer_bytes, 0, event_queue_length, &events, 0);
    if (error == ESP_OK) {
        error = uart_param_config(port, &config);
        if (error == ESP_OK) error = uart_set_pin(port, UART_PIN_NO_CHANGE, rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        if (error == ESP_OK) error = gpio_pullup_en(static_cast<gpio_num_t>(rx_pin));
        if (error != ESP_OK) uart_driver_delete(port);
    }
    if (error != ESP_OK) {
        ESP_LOGE(tag, "UART1 setup failed (%s); reader disabled", esp_err_to_name(error));
        return false;
    }
    // Drop power-on glitches; the framer still requires STX/ETX + checksum.
    uart_flush_input(port);
    xQueueReset(events);
    events_ = events;
    return true;
}

std::size_t Uart1RfidSource::read(std::span<std::uint8_t> out) {
    if (events_ == nullptr || out.empty()) return 0;
    const int received = uart_read_bytes(port, out.data(), static_cast<std::uint32_t>(out.size()), 0);
    return received > 0 ? static_cast<std::size_t>(received) : 0;
}

std::uint8_t Uart1RfidSource::take_line_errors() {
    if (events_ == nullptr) return rfid::line_error_none;
    std::uint8_t errors = rfid::line_error_none;
    uart_event_t event{};
    // Non-blocking drain; data events carry no information the reader needs.
    while (xQueueReceive(events_, &event, 0) == pdTRUE) {
        switch (event.type) {
        case UART_FIFO_OVF:
        case UART_BUFFER_FULL: errors |= rfid::line_error_overflow; break;
        case UART_FRAME_ERR:
        case UART_PARITY_ERR:
        case UART_BREAK: errors |= rfid::line_error_signal; break;
        default: break;
        }
    }
    if (errors != rfid::line_error_none) {
        // Resynchronize as the IDF driver requires after an overflow; also never
        // combine bytes received around a corrupted character into a frame.
        uart_flush_input(port);
        xQueueReset(events_);
    }
    return errors;
}
} // namespace miezmerker::esp32
