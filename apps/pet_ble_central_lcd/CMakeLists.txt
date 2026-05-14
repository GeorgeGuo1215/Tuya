##
# @file CMakeLists.txt
# @brief Pet BLE central LCD application.
#/

set(APP_PATH ${CMAKE_CURRENT_LIST_DIR})
get_filename_component(APP_NAME ${APP_PATH} NAME)

if (NOT CONFIG_ENABLE_BLUETOOTH STREQUAL "y")
    message(FATAL_ERROR "pet_ble_central_lcd requires CONFIG_ENABLE_BLUETOOTH=y")
endif()

if (NOT CONFIG_ENABLE_LIBLVGL STREQUAL "y")
    message(FATAL_ERROR "pet_ble_central_lcd requires CONFIG_ENABLE_LIBLVGL=y")
endif()

aux_source_directory(${APP_PATH}/src APP_SRC)
set(APP_INC ${APP_PATH}/include)

add_library(${EXAMPLE_LIB})

target_sources(${EXAMPLE_LIB}
    PRIVATE
        ${APP_SRC}
)

target_include_directories(${EXAMPLE_LIB}
    PRIVATE
        ${APP_INC}
)
