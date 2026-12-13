# Minimal CMake project for the ported echo server, used by the codelab's
# toolchain step:
#   python3 -m portpilot scan samples/qnx-ported-server --toolchain cmake
#   cmake -DCMAKE_TOOLCHAIN_FILE=qnx-toolchain.cmake -DQNX_ARCH=x86_64 \
#         -S samples/qnx-ported-server -B build-qnx
# It also configures on a POSIX host (the QNX control channel compiles out).
cmake_minimum_required(VERSION 3.16)
project(portpilot_echo C)

add_executable(echo-qnx server.c)
target_compile_features(echo-qnx PRIVATE c_std_11)

if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
  # io-sock: socket applications link the shared libsocket.
  target_link_libraries(echo-qnx PRIVATE socket)
endif()
