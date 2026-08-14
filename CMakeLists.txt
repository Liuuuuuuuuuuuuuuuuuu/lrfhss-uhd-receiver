cmake_minimum_required(VERSION 3.20)
project(lrfhss_uhd_receiver VERSION 0.1.0 LANGUAGES CXX)

option(LRFHSS_ENABLE_UHD "Build the USRP/UHD live-capture input" ON)
option(LRFHSS_BUILD_TESTS "Build decoder unit tests" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)

add_library(lrfhss_decoder
    src/autotx_payload.cpp
    src/burst_assembler.cpp
    src/decoder.cpp
)
target_include_directories(lrfhss_decoder PUBLIC include)
target_link_libraries(lrfhss_decoder PUBLIC PkgConfig::FFTW3F)
target_compile_options(lrfhss_decoder PRIVATE -Wall -Wextra -Wpedantic)

add_executable(lrfhss_rx src/main.cpp)
target_link_libraries(lrfhss_rx PRIVATE lrfhss_decoder)
target_compile_options(lrfhss_rx PRIVATE -Wall -Wextra -Wpedantic)

if(LRFHSS_ENABLE_UHD)
    find_package(UHD 4.0 REQUIRED)
    target_sources(lrfhss_rx PRIVATE src/uhd_source.cpp)
    if(TARGET UHD::uhd)
        target_link_libraries(lrfhss_rx PRIVATE UHD::uhd)
    else()
        target_include_directories(lrfhss_rx PRIVATE ${UHD_INCLUDE_DIRS})
        target_link_libraries(lrfhss_rx PRIVATE ${UHD_LIBRARIES})
    endif()
    target_compile_definitions(lrfhss_rx PRIVATE LRFHSS_HAVE_UHD=1)
endif()

install(TARGETS lrfhss_rx RUNTIME DESTINATION bin)

if(LRFHSS_BUILD_TESTS)
    enable_testing()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(lrfhss_tests tests/test_vectors.cpp)
    target_link_libraries(lrfhss_tests PRIVATE lrfhss_decoder)
    add_test(NAME lrfhss_unit_vectors COMMAND lrfhss_tests)
    add_test(
        NAME lrfhss_adversarial_mixture
        COMMAND ${CMAKE_COMMAND} -E env
            "LRFHSS_RX=$<TARGET_FILE:lrfhss_rx>"
            ${Python3_EXECUTABLE} -m unittest tests/test_adversarial_mixture.py
    )
    set_tests_properties(
        lrfhss_adversarial_mixture
        PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )
    add_test(
        NAME lrfhss_evidence_integrity
        COMMAND ${CMAKE_COMMAND} -E env
            "LRFHSS_RX=$<TARGET_FILE:lrfhss_rx>"
            ${Python3_EXECUTABLE} -m unittest tests/test_evidence_integrity.py
    )
    set_tests_properties(
        lrfhss_evidence_integrity
        PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )
endif()
