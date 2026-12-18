cmake_minimum_required(VERSION 3.20)
project(SkyproWin LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

set(SKYPRO_SHARED_CORE_SOURCES
    src/core/VhidClient.cpp
    src/core/HidRelay.cpp
    src/core/HookManager.cpp
    src/core/ControlPipeServer.cpp
    src/mirror/DwmMirror.cpp
)

# Headless console/service runner
add_executable(SkyproWinCore
    src/core/main.cpp
    ${SKYPRO_SHARED_CORE_SOURCES}
)
target_include_directories(SkyproWinCore PRIVATE src)
target_link_libraries(SkyproWinCore PRIVATE user32 advapi32 ole32 d3d11 dxgi dwmapi)

# Full System Tray & 3-Gate Control Panel App
add_executable(SkyproWinApp WIN32
    src/ui/TrayAppMain.cpp
    ${SKYPRO_SHARED_CORE_SOURCES}
)
target_include_directories(SkyproWinApp PRIVATE src)
target_link_libraries(SkyproWinApp PRIVATE user32 shell32 advapi32 ole32 d3d11 dxgi dwmapi)
target_link_options(SkyproWinApp PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
set_target_properties(SkyproWinApp PROPERTIES VS_DPI_AWARE "PerMonitor")

# Built-in diagnostic & comparison GUI tester
add_executable(SkyproWinTester WIN32
    src/ui/TesterMain.cpp
)
target_include_directories(SkyproWinTester PRIVATE src)
target_link_libraries(SkyproWinTester PRIVATE user32 gdi32)

# Unit tests
enable_testing()
add_executable(test_vk_mapping
    tests/test_vk_mapping.cpp
    src/core/HidRelay.cpp
    src/core/VhidClient.cpp
)
target_include_directories(test_vk_mapping PRIVATE src)
target_link_libraries(test_vk_mapping PRIVATE user32)
add_test(NAME vk_mapping_and_dpi COMMAND test_vk_mapping)
