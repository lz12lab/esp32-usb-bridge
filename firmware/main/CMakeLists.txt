idf_component_register(SRCS "app_main.cpp" "bridge_usb.cpp" "bridge_tunnel.c" "tunnel_auth.c" "pairing_gate.c" "bridge_discovery.c" "discovery_protocol.c"
    "bridge_platform.c" "platform_validation.c"
    INCLUDE_DIRS "."
    REQUIRES bootloader_support usbipdcpp usb asio spdlog pthread esp-tls esp_timer nvs_flash esp_wifi
        esp_netif esp_event esp_http_server esp_driver_gpio mbedtls json microlink
    EMBED_TXTFILES "web_setup.html")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
target_compile_definitions(${COMPONENT_LIB} PRIVATE SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_WARN)
