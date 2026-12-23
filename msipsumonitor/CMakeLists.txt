cmake_minimum_required(VERSION 3.16)

project(MsiPsuMonitor VERSION 2.2.0 LANGUAGES CXX)

include(GNUInstallDirs)

option(MSIPSU_BUILD_TESTS "Build MsiPsuMonitor unit tests (CTest)" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenGL REQUIRED)
find_package(glfw3 REQUIRED)
find_package(CURL REQUIRED)
# Header-only dependency used by src/PSU.cpp; previously found only by
# accident in /usr/include. The Arch package nlohmann-json ships a CMake file.
find_package(nlohmann_json 3 REQUIRED)

add_executable(MsiPsuMonitor

    src/main.cpp

    src/Panels/MainWindow.cpp
    src/Panels/ValueDisplay.cpp
    src/Panels/ControlPanel.cpp
    src/Panels/TelemetryPanel.cpp
    src/Panels/GraphPanel.cpp

    # Views, core (API, states, formats, settings), theme, icons.
    src/Views/OverviewView.cpp
    src/Views/AnalyticsView.cpp
    src/Views/EventsView.cpp
    src/Views/SessionsView.cpp
    src/Views/DiagnosticsView.cpp
    src/Views/SettingsView.cpp
    src/Views/AboutView.cpp
    src/Views/ViewCommon.cpp
    src/Theme/Theme.cpp
    src/Widgets/Icons.cpp
    src/Core/Http.cpp
    src/Core/ApiClient.cpp
    src/Core/ApiParsers.cpp
    src/Core/Status.cpp
    src/Core/Format.cpp
    src/Core/Settings.cpp
    src/Core/Export.cpp
    src/Core/Decimate.cpp
    src/Core/PngWriter.cpp
    # Single instance, msipsumonitor:// URLs, autostart.
    src/Core/SingleInstance.cpp
    src/Core/Launch.cpp
    src/Core/Autostart.cpp

    src/PSU.cpp
    src/Core/Parsers.cpp
    src/Widgets/PlotHelpers.cpp

    src/Localization/Loc.cpp

    external/imgui/imgui.cpp
    external/imgui/imgui_draw.cpp
    external/imgui/imgui_tables.cpp
    external/imgui/imgui_widgets.cpp

    external/imgui/backends/imgui_impl_glfw.cpp
    external/imgui/backends/imgui_impl_opengl3.cpp

    external/implot/implot.cpp
    external/implot/implot_items.cpp
)

target_include_directories(MsiPsuMonitor PRIVATE

    src

    external/imgui
    external/imgui/backends

    external/implot
)

target_link_libraries(MsiPsuMonitor PRIVATE

    glfw
    OpenGL::GL
    CURL::libcurl
    nlohmann_json::nlohmann_json
)

target_compile_definitions(MsiPsuMonitor PRIVATE
    MSIPSU_VERSION="${PROJECT_VERSION}-dev"
)

set_target_properties(MsiPsuMonitor PROPERTIES
    OUTPUT_NAME msipsumonitor
)

install(TARGETS MsiPsuMonitor
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

install(FILES packaging/io.github.pawel.msipsumonitor.desktop
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
)

set(MSIPSU_ICON_SIZES 16 22 24 32 48 64 128 256 512)

foreach(ICON_SIZE IN LISTS MSIPSU_ICON_SIZES)
    install(
        FILES "assets/icons/hicolor/${ICON_SIZE}x${ICON_SIZE}/apps/io.github.pawel.msipsumonitor.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${ICON_SIZE}x${ICON_SIZE}/apps"
    )
endforeach()

if(MSIPSU_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
