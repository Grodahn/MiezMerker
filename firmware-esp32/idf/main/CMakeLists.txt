idf_component_register(SRCS "app_main.cpp" "board.cpp" "nimble_peripheral.cpp"
    "../../src/persistent_state.cpp" "../../src/composition.cpp" INCLUDE_DIRS "." "../../include"
    REQUIRES firmware-core ble-sync offline-auth bt nvs_flash esp_timer esp_driver_gpio
        esp_driver_usb_serial_jtag esp_driver_uart bootloader_support mbedtls esp_app_format)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
# Independent of PROJECT_VER: this ID is local serial diagnostics only.
add_custom_target(mm-local-build-id
    COMMAND "${CMAKE_COMMAND}" "-DMM_SOURCE_DIR=${CMAKE_CURRENT_LIST_DIR}"
        "-DMM_OUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/build_id.hpp"
        -P "${CMAKE_CURRENT_LIST_DIR}/build_id.cmake"
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/build_id.hpp"
    VERBATIM)
add_dependencies(${COMPONENT_LIB} mm-local-build-id)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(CONFIG_MM_DEV_SYNTHETIC_INPUT)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/../../../protocol/fixtures/offline-credential-v1.json" MM_FIXTURE)
    string(JSON MM_ISSUER_X GET "${MM_FIXTURE}" issuer_public_key x)
    string(JSON MM_ISSUER_Y GET "${MM_FIXTURE}" issuer_public_key y)
    string(JSON MM_ORG GET "${MM_FIXTURE}" organization_id)
    string(JSON MM_CREDENTIAL GET "${MM_FIXTURE}" credential_jwt)
    string(JSON MM_PROOF GET "${MM_FIXTURE}" challenge_signature_b64u)
    string(JSON MM_RECEIPT GET "${MM_FIXTURE}" claim_receipt_jwt)
    configure_file(auth_vectors.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/auth_vectors.hpp" @ONLY)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_sources(${COMPONENT_LIB} PRIVATE crypto_selftest.cpp)
endif()

# Build profile is independent of sdkconfig so stale development caches fail closed.
option(MM_DEVELOPMENT_BUILD "Explicit development firmware (never release)" OFF)
if((CONFIG_MM_DEV_GPIO_RFID OR CONFIG_MM_DEV_SYNTHETIC_INPUT OR CONFIG_MM_DEV_UART_DIAG) AND NOT MM_DEVELOPMENT_BUILD)
    message(FATAL_ERROR "Development inputs forbidden in release: use a separate build with -DMM_DEVELOPMENT_BUILD=ON")
endif()
if(CONFIG_MM_DEV_UART_DIAG)
    # Strict pin validation (#202): never share BOOT/strapping or the GPIO mock pin.
    if(CONFIG_MM_DEV_UART_DIAG_RX_PIN MATCHES "^(2|8|9)$")
        message(FATAL_ERROR "UART diagnostic RX GPIO${CONFIG_MM_DEV_UART_DIAG_RX_PIN} is a strapping/BOOT pin")
    endif()
    if(CONFIG_MM_DEV_GPIO_RFID AND CONFIG_MM_DEV_UART_DIAG_RX_PIN EQUAL CONFIG_MM_DEV_GPIO_RFID_PIN)
        message(FATAL_ERROR "UART diagnostic RX GPIO${CONFIG_MM_DEV_UART_DIAG_RX_PIN} conflicts with the development GPIO RFID button")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MM_DEV_UART_DIAG=1)
    target_sources(${COMPONENT_LIB} PRIVATE dev_uart_sniffer.cpp "../../src/dev_uart_diag.cpp")
endif()
if(CONFIG_MM_RFID_UART_READER)
    # Production reader (#203): explicit module type, board-owned RX pin, UART1 exclusive.
    if(CONFIG_MM_DEV_UART_DIAG)
        message(FATAL_ERROR "Production RFID UART reader and #202 UART diagnostics both need UART1 RX: disable one")
    endif()
    if(NOT CONFIG_MM_RFID_MODULE_ID)
        message(FATAL_ERROR "CONFIG_MM_RFID_MODULE_ID is empty: configure a registered module type (hardware/rfid-modules)")
    endif()
    if(CONFIG_MM_RFID_UART_RX_PIN MATCHES "^(2|8|9)$")
        message(FATAL_ERROR "RFID UART RX GPIO${CONFIG_MM_RFID_UART_RX_PIN} is a strapping/BOOT pin")
    endif()
    if(CONFIG_MM_DEV_GPIO_RFID AND CONFIG_MM_RFID_UART_RX_PIN EQUAL CONFIG_MM_DEV_GPIO_RFID_PIN)
        message(FATAL_ERROR "RFID UART RX GPIO${CONFIG_MM_RFID_UART_RX_PIN} conflicts with the development GPIO RFID button")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MM_RFID_UART_READER=1)
    target_sources(${COMPONENT_LIB} PRIVATE rfid_uart1.cpp "../../src/rfid_uart_reader.cpp")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../clock_policy.cmake")
if(CONFIG_MM_DEV_GPIO_RFID)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MM_DEV_GPIO_RFID=1)
    target_sources(${COMPONENT_LIB} PRIVATE "../../src/dev_button_reader.cpp")
endif()
