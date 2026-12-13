#pragma once
#if !defined(MM_RFID_UART_READER) || MM_RFID_UART_READER != 1
#error "Production UART RFID reader is not enabled in this build"
#endif
#include "miezmerker/rfid_uart_reader.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace miezmerker::esp32 {
// Receive-only ESP-IDF UART1 byte source for the production RFID reader (#203).
// Polled non-blocking from the main loop; no task, no chip data retained here.
class Uart1RfidSource final : public rfid::UartByteSource {
public:
    // Installs UART1 with the module profile's format on the board RX GPIO.
    // Returns false (reader disabled, fail closed) on any driver error.
    bool start(const rfid::ModuleProfile& module, int rx_pin);
    std::size_t read(std::span<std::uint8_t> out) override;
    std::uint8_t take_line_errors() override;
private:
    QueueHandle_t events_{nullptr};
};
} // namespace miezmerker::esp32
