cmake_minimum_required(VERSION 3.20)
project(kyn LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(kyn WIN32
  src/main.cpp
  src/webview.cpp
  src/server.cpp
  src/client.cpp
)

target_include_directories(kyn PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/third_party/sdk/build/native/include
)

target_compile_definitions(kyn PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(kyn PRIVATE -O2 -Wall -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(kyn PRIVATE ws2_32 ole32 oleaut32 uuid user32 gdi32 shell32 shlwapi advapi32)
target_link_options(kyn PRIVATE -municode -mwindows -static -static-libgcc -static-libstdc++)

add_custom_command(TARGET kyn POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_SOURCE_DIR}/third_party/sdk/build/native/x64/WebView2Loader.dll"
    "$<TARGET_FILE_DIR:kyn>/WebView2Loader.dll"
)