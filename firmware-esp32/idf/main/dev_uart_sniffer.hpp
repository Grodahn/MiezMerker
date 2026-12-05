#pragma once
#if !defined(MM_DEV_UART_DIAG) || MM_DEV_UART_DIAG != 1
#error "Raw UART reader diagnostics are development-only and unavailable in production"
#endif

namespace miezmerker::esp32 {
// Starts the receive-only #202 sniffer task on UART1. It shares no state with
// Core/BLE and does not take the board state mutex.
void start_dev_uart_sniffer();
} // namespace miezmerker::esp32
