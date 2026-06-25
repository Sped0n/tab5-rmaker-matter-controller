set(ldfragments linker.lf)

idf_component_register(
    SRC_DIRS "." "devices" "model" "ui" "viewmodel"
    INCLUDE_DIRS "." "devices" "model" "ui" "viewmodel"
    REQUIRES app_controller
    PRIV_REQUIRES console esp_driver_ledc esp_event esp_io_expander esp_wifi freertos nvs_flash power_monitor_ina226
    LDFRAGMENTS "${ldfragments}")

target_compile_options(${COMPONENT_LIB} PRIVATE "-Wno-format")
set_property(TARGET ${COMPONENT_LIB} PROPERTY CXX_STANDARD 17)
target_compile_options(${COMPONENT_LIB} PRIVATE "-DCHIP_HAVE_CONFIG_H")
