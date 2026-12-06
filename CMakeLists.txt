cmake_minimum_required(VERSION 3.20)
project(Frost-Cli VERSION 1.0.0 LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "Frost-Cli currently targets Windows 10/11.")
endif()

add_executable(Frost-Cli WIN32
  src/main.cpp
  src/esp.cpp
  imgui.cpp
  imgui_draw.cpp
  imgui_tables.cpp
  imgui_widgets.cpp
  imgui_demo.cpp # Reference UI from the uploaded Dear ImGui project
  backends/imgui_impl_win32.cpp
  backends/imgui_impl_dx11.cpp
)
target_compile_features(Frost-Cli PRIVATE cxx_std_17)
target_include_directories(Frost-Cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(Frost-Cli PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(Frost-Cli PRIVATE d3d11 dxgi dwmapi gdi32)
if(MSVC)
  target_compile_options(Frost-Cli PRIVATE /W4 /permissive- /EHsc)
  set_property(TARGET Frost-Cli PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
set_target_properties(Frost-Cli PROPERTIES OUTPUT_NAME "Frost-Cli")
