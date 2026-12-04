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

option(ZENRPC_BUILD_RPC "Build the Linux TCP/Protobuf Echo demo" OFF)
if(ZENRPC_BUILD_RPC)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The RPC demo requires Linux (WSL is supported)")
    endif()

    find_package(Protobuf 3.0 REQUIRED)
    find_package(Boost REQUIRED CONFIG)
    find_package(Threads REQUIRED)
    find_path(MUDUO_INCLUDE_DIR NAMES muduo/net/TcpServer.h REQUIRED)
    find_library(MUDUO_NET_LIBRARY NAMES muduo_net REQUIRED)
    find_library(MUDUO_BASE_LIBRARY NAMES muduo_base REQUIRED)

    protobuf_generate_cpp(ECHO_PROTO_SOURCES ECHO_PROTO_HEADERS proto/echo.proto)
    add_library(zenrpc_echo_proto STATIC ${ECHO_PROTO_SOURCES} ${ECHO_PROTO_HEADERS})
    target_include_directories(zenrpc_echo_proto PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(zenrpc_echo_proto PUBLIC protobuf::libprotobuf)
    target_compile_features(zenrpc_echo_proto PUBLIC cxx_std_17)

    add_executable(zenrpc_server examples/echo_server.cpp)
    target_include_directories(zenrpc_server SYSTEM PRIVATE "${MUDUO_INCLUDE_DIR}")
    target_link_libraries(zenrpc_server PRIVATE zenrpc zenrpc_echo_proto Boost::boost
                          "${MUDUO_NET_LIBRARY}" "${MUDUO_BASE_LIBRARY}" Threads::Threads)

    add_executable(zenrpc_client examples/echo_client.cpp)
    target_link_libraries(zenrpc_client PRIVATE zenrpc zenrpc_echo_proto)

    if(BUILD_TESTING)
        find_package(Python3 3.7 REQUIRED COMPONENTS Interpreter)
        foreach(test_case IN ITEMS echo fragmented consecutive payload_limit invalid_rpc invalid_frame
                client_reuse client_fragmented_response client_request_id client_timeout
                client_disconnect client_reset
                client_unknown_method client_invalid_request client_unspecified_status
                client_unknown_status client_invalid_response client_invalid_result)
            add_test(NAME tcp.${test_case} COMMAND Python3::Interpreter
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/tcp_tests.py"
                     ${test_case} $<TARGET_FILE:zenrpc_server> $<TARGET_FILE:zenrpc_client>)
            set_tests_properties(tcp.${test_case} PROPERTIES TIMEOUT 15)
        endforeach()
    endif()
endif()
