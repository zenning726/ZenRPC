cmake_minimum_required(VERSION 3.20)
project(ZenRPC VERSION 0.1.0 LANGUAGES CXX)

add_library(zenrpc src/frame.cpp)
target_include_directories(zenrpc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(zenrpc PUBLIC cxx_std_17)

include(CTest)
if(BUILD_TESTING)
    add_executable(frame_tests tests/frame_tests.cpp)
    target_link_libraries(frame_tests PRIVATE zenrpc)

    foreach(test_case IN ITEMS
            wire_format
            empty_payload
            fragmented_frame
            consecutive_frames
            invalid_header
            payload_limits
            invalid_message_type)
        add_test(NAME frame.${test_case} COMMAND frame_tests ${test_case})
    endforeach()
endif()
