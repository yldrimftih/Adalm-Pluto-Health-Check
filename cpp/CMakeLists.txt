cmake_minimum_required(VERSION 3.20)
project(pluto_health LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# ---- third party (fetched at configure time) ---------------------------------
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw   GIT_REPOSITORY https://github.com/glfw/glfw.git     GIT_TAG 3.4     GIT_SHALLOW TRUE)
# ImPlot v0.16 is the last release with the classic API; pair it with ImGui 1.90.x.
FetchContent_Declare(imgui  GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.90.9 GIT_SHALLOW TRUE)
FetchContent_Declare(implot GIT_REPOSITORY https://github.com/epezent/implot.git GIT_TAG v0.16  GIT_SHALLOW TRUE)
FetchContent_Declare(json   URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(glfw imgui implot json)

find_package(OpenGL REQUIRED)

add_library(imgui_lib STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/imgui_demo.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
  ${implot_SOURCE_DIR}/implot.cpp
  ${implot_SOURCE_DIR}/implot_items.cpp)
target_include_directories(imgui_lib PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${implot_SOURCE_DIR})
target_link_libraries(imgui_lib PUBLIC glfw OpenGL::GL)

# ---- core (no GUI) -------------------------------------------------------------
add_library(pluto_core STATIC
  src/dsp.cpp
  src/config.cpp
  src/pluto_iio.cpp
  src/sim.cpp
  src/scpi.cpp
  src/checks.cpp
  src/compare.cpp)
target_include_directories(pluto_core PUBLIC src)
target_link_libraries(pluto_core PUBLIC nlohmann_json::nlohmann_json)
if(WIN32)
  target_link_libraries(pluto_core PUBLIC ws2_32)
else()
  target_link_libraries(pluto_core PUBLIC dl pthread)
endif()

# ---- GUI -----------------------------------------------------------------------
add_executable(pluto_health_gui src/main.cpp src/app.cpp)
target_link_libraries(pluto_health_gui PRIVATE pluto_core imgui_lib)
if(MINGW)
  # -mwindows: GUI subsystem (no console window); entry goes through WinMain -> main
  target_link_options(pluto_health_gui PRIVATE -static -static-libgcc -static-libstdc++ -mwindows)
endif()

# ---- headless runner + DSP self test ---------------------------------------------
add_executable(pluto_health_cli src/cli.cpp)
target_link_libraries(pluto_health_cli PRIVATE pluto_core)
add_executable(dsp_selftest src/dsp_selftest.cpp)
target_link_libraries(dsp_selftest PRIVATE pluto_core)
if(MINGW)
  target_link_options(pluto_health_cli PRIVATE -static -static-libgcc -static-libstdc++)
  target_link_options(dsp_selftest PRIVATE -static -static-libgcc -static-libstdc++)
endif()
