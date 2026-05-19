cmake_minimum_required(VERSION 3.15)
project(PrivDedup LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(blake3_portable
    third_party/blake3/c/blake3.c
    third_party/blake3/c/blake3_dispatch.c
    third_party/blake3/c/blake3_portable.c
)

target_include_directories(blake3_portable PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/blake3/c
)

target_compile_definitions(blake3_portable PRIVATE
    BLAKE3_NO_SSE2
    BLAKE3_NO_SSE41
    BLAKE3_NO_AVX2
    BLAKE3_NO_AVX512
    BLAKE3_USE_NEON=0
)

add_library(priv_dedup_lib
    src/bucket.cpp
    src/communication.cpp
    src/dataset.cpp
    src/dedup_protocol.cpp
    src/key_exchange.cpp
    src/network.cpp
)

target_include_directories(priv_dedup_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(priv_dedup_lib PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
)

find_package(OpenSSL QUIET)
if (OpenSSL_FOUND)
    target_link_libraries(priv_dedup_lib PUBLIC
        blake3_portable
        OpenSSL::Crypto
    )
else()
    target_include_directories(priv_dedup_lib PUBLIC
        /usr/include/node
    )
    target_link_libraries(priv_dedup_lib PUBLIC
        blake3_portable
        /usr/lib/x86_64-linux-gnu/libcrypto.so.3
    )
endif()

add_executable(priv_dedup
    src/main.cpp
)

target_compile_options(priv_dedup PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
)

target_link_libraries(priv_dedup PRIVATE priv_dedup_lib)
