cmake_minimum_required(VERSION 3.5)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(EXTRA_COMPONENT_DIRS
    ${extra_components_dirs_append})

add_compile_options(-fdiagnostics-color=always)

idf_build_set_property(__BUILD_COMPONENT_DEPGRAPH_ENABLED 1)

project(matter_controller_m5tab)

idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os;-DCHIP_HAVE_CONFIG_H;-DCHIP_CONFIG_MAX_ATTRIBUTE_STORE_ELEMENT_SIZE=2560;-DCONFIG_CHIP_ENABLE_PAIRING_AUTOSTART=0" APPEND)
idf_build_set_property(C_COMPILE_OPTIONS "-Os" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-Wno-format-nonliteral;-Wno-format-security;-Wformat=0" APPEND)
