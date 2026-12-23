# MsiPsuMonitor tests (CTest). Every test is a separate executable:
#
#     ctest --test-dir <build-directory> --output-on-failure
#
# They test logic independent of the window (no GLFW/OpenGL/ImGui).
add_executable(msipsu_test_smoke test_smoke.cpp)
add_test(NAME msipsu_smoke COMMAND msipsu_test_smoke)

# Parsing tolerant of bad records, minute average with quality
# flags, and chart gaps.
set(MSIPSU_TEST_SOURCES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src")

add_executable(msipsu_test_parsers
    test_parsers.cpp
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Parsers.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Localization/Loc.cpp")
target_include_directories(msipsu_test_parsers PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
target_link_libraries(msipsu_test_parsers PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME msipsu_parsers COMMAND msipsu_test_parsers)

add_executable(msipsu_test_minute_average test_minute_average.cpp)
target_include_directories(msipsu_test_minute_average PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_minute_average COMMAND msipsu_test_minute_average)

add_executable(msipsu_test_plot_gaps
    test_plot_gaps.cpp
    "${MSIPSU_TEST_SOURCES_DIR}/Widgets/PlotHelpers.cpp")
target_include_directories(msipsu_test_plot_gaps PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_plot_gaps COMMAND msipsu_test_plot_gaps)

# Long ranges from psud aggregates (parser + series with gaps).
add_executable(msipsu_test_aggregate
    test_aggregate.cpp
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Parsers.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Widgets/PlotHelpers.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Localization/Loc.cpp")
target_include_directories(msipsu_test_aggregate PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
target_link_libraries(msipsu_test_aggregate PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME msipsu_aggregate COMMAND msipsu_test_aggregate)

# Logic of the views (no window): formats, states, settings,
# decimation, API parsers, export (CSV/HTML/JSON/PNG), translation completeness.
add_executable(msipsu_test_format test_format.cpp "${MSIPSU_TEST_SOURCES_DIR}/Core/Format.cpp")
target_include_directories(msipsu_test_format PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_format COMMAND msipsu_test_format)

add_executable(msipsu_test_status test_status.cpp "${MSIPSU_TEST_SOURCES_DIR}/Core/Status.cpp")
target_include_directories(msipsu_test_status PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_status COMMAND msipsu_test_status)

add_executable(msipsu_test_settings test_settings.cpp
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Settings.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Export.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Format.cpp")
target_include_directories(msipsu_test_settings PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
target_link_libraries(msipsu_test_settings PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME msipsu_settings COMMAND msipsu_test_settings)

add_executable(msipsu_test_decimate test_decimate.cpp "${MSIPSU_TEST_SOURCES_DIR}/Core/Decimate.cpp")
target_include_directories(msipsu_test_decimate PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_decimate COMMAND msipsu_test_decimate)

add_executable(msipsu_test_api_parsers test_api_parsers.cpp "${MSIPSU_TEST_SOURCES_DIR}/Core/ApiParsers.cpp")
target_include_directories(msipsu_test_api_parsers PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
target_link_libraries(msipsu_test_api_parsers PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME msipsu_api_parsers COMMAND msipsu_test_api_parsers)

add_executable(msipsu_test_export test_export.cpp
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Export.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Core/PngWriter.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Format.cpp")
target_include_directories(msipsu_test_export PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
target_link_libraries(msipsu_test_export PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME msipsu_export COMMAND msipsu_test_export)

add_executable(msipsu_test_localization test_localization.cpp "${MSIPSU_TEST_SOURCES_DIR}/Localization/Loc.cpp")
target_include_directories(msipsu_test_localization PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_localization COMMAND msipsu_test_localization)

# msipsumonitor:// URLs, single instance, autostart.
add_executable(msipsu_test_integration_desktop test_integration_desktop.cpp
    "${MSIPSU_TEST_SOURCES_DIR}/Core/SingleInstance.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Launch.cpp"
    "${MSIPSU_TEST_SOURCES_DIR}/Core/Autostart.cpp")
target_include_directories(msipsu_test_integration_desktop PRIVATE "${MSIPSU_TEST_SOURCES_DIR}")
add_test(NAME msipsu_integration_desktop COMMAND msipsu_test_integration_desktop)
