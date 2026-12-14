cmake_minimum_required(VERSION 3.14)
project(moon-flare
    VERSION 0.18.2
    DESCRIPTION "Moon Flare: multi-kind energy dashboard (daemon, REST, plugins, TUI)"
    LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# One version for the daemon, CLI, MCP and TUI identity strings.
add_compile_definitions(MF_VERSION="${PROJECT_VERSION}")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR
        "In-source builds are not supported. Run:\n"
        "  cmake -S . -B build && cmake --build build")
endif()

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(NCURSESW REQUIRED IMPORTED_TARGET ncursesw)
pkg_check_modules(LIBSYSTEMD REQUIRED IMPORTED_TARGET libsystemd)

# Where an install puts the plugins and mf_gatt.  The daemon and the JK
# plugin compile these in as their defaults, so any CMAKE_INSTALL_PREFIX
# works without plugin_dir / gatt_bin in moonflared.json.  The plugin dir is
# $prefix/lib/moon-flare, not the multiarch LIBDIR (KD 20).
set(MF_PLUGIN_SUBDIR lib/moon-flare)
set(MF_PLUGIN_DIR "${CMAKE_INSTALL_PREFIX}/${MF_PLUGIN_SUBDIR}")
set(MF_GATT_BIN "${CMAKE_INSTALL_FULL_LIBEXECDIR}/mf_gatt")
add_compile_definitions(MF_PLUGIN_DIR="${MF_PLUGIN_DIR}" MF_GATT_BIN="${MF_GATT_BIN}")

# libviper/VDK drives the TUI.  It builds against a libviper checkout, by
# default one cloned beside this one (../libviper) and built in place
# (cmake . && make there); -DLIBVIPER_SOURCE_DIR=<path> points elsewhere.
# The headers come from the checkout's top directory, laid out as an
# installed libviper has them, so an older vdk.h in /usr/local/include
# cannot stand in for them.
set(MF_LIBVIPER_MIN 12.0.0)
set(LIBVIPER_SOURCE_DIR "${PROJECT_SOURCE_DIR}/../libviper"
    CACHE PATH "Path to a libviper checkout, built in place (holds vdk.h and libvdk.so)")
get_filename_component(LIBVIPER_SOURCE_DIR "${LIBVIPER_SOURCE_DIR}" ABSOLUTE)
if(NOT EXISTS "${LIBVIPER_SOURCE_DIR}/vdk.h" OR NOT EXISTS "${LIBVIPER_SOURCE_DIR}/vkmio.h")
    message(FATAL_ERROR
        "No libviper checkout at ${LIBVIPER_SOURCE_DIR}.  Clone it beside "
        "moonflare and build it there:\n"
        "  git clone https://github.com/TragicWarrior/libviper.git\n"
        "  cd libviper && cmake . && make\n"
        "or pass -DLIBVIPER_SOURCE_DIR=<path>.")
endif()
file(STRINGS "${LIBVIPER_SOURCE_DIR}/CMakeLists.txt" _mf_lv_lines
     REGEX "PROJECT_VERSION [0-9]|project\\(.* VERSION [0-9]|SOVERSION [0-9]")
string(REGEX MATCH "(PROJECT_VERSION|project\\([^)]* VERSION) ([0-9]+\\.[0-9]+\\.[0-9]+)"
       _mf_lv "${_mf_lv_lines}")
set(LIBVIPER_VERSION "${CMAKE_MATCH_2}")
string(REGEX MATCH "SOVERSION ([0-9]+)" _mf_lv "${_mf_lv_lines}")
set(LIBVIPER_SOVERSION "${CMAKE_MATCH_1}")
if(NOT LIBVIPER_SOVERSION)
    string(REGEX MATCH "^[0-9]+" LIBVIPER_SOVERSION "${LIBVIPER_VERSION}")
endif()
if(NOT LIBVIPER_VERSION)
    message(FATAL_ERROR
        "Cannot read libviper's version from ${LIBVIPER_SOURCE_DIR}/CMakeLists.txt.")
endif()
if(LIBVIPER_VERSION VERSION_LESS MF_LIBVIPER_MIN)
    message(FATAL_ERROR
        "libviper at ${LIBVIPER_SOURCE_DIR} is ${LIBVIPER_VERSION}; moonflare "
        "needs ${MF_LIBVIPER_MIN} or newer.  Update and rebuild it:\n"
        "  cd ${LIBVIPER_SOURCE_DIR} && git pull && cmake . && make\n"
        "Check that git pull succeeded.  Before libviper 7.8.2, every build "
        "rewrote its tracked libviper.pc and the next pull stops on that "
        "change; run git checkout -- libviper.pc there first.")
endif()
# Built in place, or in a build/ directory inside the checkout.
unset(LIBVIPER_LIBRARY)
foreach(_mf_dir "${LIBVIPER_SOURCE_DIR}" "${LIBVIPER_SOURCE_DIR}/build")
    if(NOT LIBVIPER_LIBRARY AND EXISTS "${_mf_dir}/libvdk.so")
        set(LIBVIPER_LIBRARY "${_mf_dir}/libvdk.so")
    endif()
endforeach()
if(NOT LIBVIPER_LIBRARY)
    message(FATAL_ERROR
        "libviper at ${LIBVIPER_SOURCE_DIR} is not built (no libvdk.so):\n"
        "  cd ${LIBVIPER_SOURCE_DIR} && cmake . && make")
endif()
get_filename_component(LIBVIPER_LIBRARY_DIR "${LIBVIPER_LIBRARY}" DIRECTORY)
# A library built before the last pull does not match the headers.
get_filename_component(_mf_vdk_real "${LIBVIPER_LIBRARY}" REALPATH)
get_filename_component(_mf_vdk_soname
    "${LIBVIPER_LIBRARY_DIR}/libvdk.so.${LIBVIPER_SOVERSION}" REALPATH)
get_filename_component(_mf_vdk_name "${_mf_vdk_real}" NAME)
if(NOT _mf_vdk_name STREQUAL "libvdk.so.${LIBVIPER_VERSION}"
   OR NOT _mf_vdk_soname STREQUAL _mf_vdk_real)
    message(FATAL_ERROR
        "${LIBVIPER_LIBRARY} is ${_mf_vdk_name}, but the libviper checkout is "
        "${LIBVIPER_VERSION}.  Rebuild it:\n"
        "  cmake --build ${LIBVIPER_LIBRARY_DIR}")
endif()
message(STATUS "libviper ${LIBVIPER_VERSION}: ${LIBVIPER_LIBRARY_DIR}")

set(MF_WARN -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
# protothread.h uses GCC labels-as-values; drop -Wpedantic there.
# -Wno-unused-parameter silences protothread_deinit when NDEBUG is set.
set(MF_WARN_PT -Wall -Wextra -Wshadow -Wconversion -Wno-unused-parameter)

# Vendored cJSON (Dave Gamble). Used by config (PR-3) and REST generate/parse.
add_library(mf_cjson STATIC third_party/cJSON/cJSON.c)
target_include_directories(mf_cjson PUBLIC ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_compile_options(mf_cjson PRIVATE -w)
# Plugins (shared libraries) link it too.
set_target_properties(mf_cjson PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Vendored picohttpparser (Kazuho Oku et al., MIT).
add_library(mf_phr STATIC third_party/picohttpparser/picohttpparser.c)
target_include_directories(mf_phr PUBLIC ${CMAKE_SOURCE_DIR}/third_party/picohttpparser)
target_compile_options(mf_phr PRIVATE -w)

enable_testing()

add_executable(moonflared src/moonflared.c src/http/http_pt.c src/plugin/loader.c src/config/config.c src/rest/routes.c src/rest/secret.c src/rest/discover.c src/device/device.c src/device/cell_watch.c src/system/system.c
    src/phantom/phantom.c src/phantom/average.c)
target_include_directories(moonflared PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/http
    ${CMAKE_SOURCE_DIR}/src/plugin
    ${CMAKE_SOURCE_DIR}/src/config
    ${CMAKE_SOURCE_DIR}/src/device
    ${CMAKE_SOURCE_DIR}/src/phantom
    ${CMAKE_SOURCE_DIR}/src/rest)
target_compile_definitions(moonflared PRIVATE _GNU_SOURCE)
target_compile_options(moonflared PRIVATE ${MF_WARN_PT})
target_link_libraries(moonflared PRIVATE mf_phr mf_cjson ${CMAKE_DL_LIBS} m)

add_executable(moonflare
    src/moonflare.c
    src/debug/mf_backtrace.c
    src/tui/ui_screen.c
    src/tui/menubar.c
    src/tui/dashboard.c
    src/tui/pack_view.c
    src/tui/device_settings.c
    src/tui/http_client.c
    src/tui/layout.c
    src/tui/mouse.c
    src/tui/picker.c
    src/tui/tui_state.c
    src/system/system.c
    src/config/config.c)
target_include_directories(moonflare PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/tui
    ${CMAKE_SOURCE_DIR}/src/config
    ${CMAKE_SOURCE_DIR}/include)
target_include_directories(moonflare SYSTEM PRIVATE ${LIBVIPER_SOURCE_DIR})
target_link_libraries(moonflare PRIVATE
    mf_cjson "${LIBVIPER_LIBRARY}" PkgConfig::NCURSESW m)
target_compile_definitions(moonflare PRIVATE _GNU_SOURCE)
target_compile_options(moonflare PRIVATE ${MF_WARN})
# Installed, the TUI finds its own copy of libvdk in the plugin dir (see
# the install rules), wherever the prefix is.
file(RELATIVE_PATH _mf_tui_rpath "${CMAKE_INSTALL_FULL_BINDIR}" "${MF_PLUGIN_DIR}")
set_target_properties(moonflare PROPERTIES
    OUTPUT_NAME moonflare-tui
    BUILD_RPATH ${LIBVIPER_LIBRARY_DIR}
    INSTALL_RPATH "$ORIGIN/${_mf_tui_rpath}"
    ENABLE_EXPORTS ON)

add_executable(moonflare-cli
    src/cli/main.c
    src/cli/cli_http.c
    src/cli/cli_addr.c
    src/cli/cli_render.c
    src/cli/mcp.c
    src/config/config.c)
target_include_directories(moonflare-cli PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/config
    ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_compile_definitions(moonflare-cli PRIVATE _GNU_SOURCE)
target_compile_options(moonflare-cli PRIVATE ${MF_WARN})
target_link_libraries(moonflare-cli PRIVATE mf_cjson m)

add_executable(test_jk_proto
    src/jk/jk_proto.c
    tests/test_jk_proto.c
)
target_include_directories(test_jk_proto PRIVATE src/jk src)
add_test(NAME jk_proto COMMAND test_jk_proto)

add_executable(test_classic_codec
    src/classic/classic_codec.c
    tests/test_classic_codec.c
)
target_include_directories(test_classic_codec PRIVATE src/classic src)
add_test(NAME classic_codec COMMAND test_classic_codec)

add_executable(test_config
    src/config/config.c
    tests/test_config.c
)
target_include_directories(test_config PRIVATE src third_party/cJSON)
target_link_libraries(test_config PRIVATE mf_cjson)
target_compile_definitions(test_config PRIVATE MF_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME config COMMAND test_config)

add_library(mf_demo SHARED src/plugins/demo/plugin.c)
target_include_directories(mf_demo PRIVATE ${CMAKE_SOURCE_DIR}/include)
set_target_properties(mf_demo PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_demo"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/demo_plugins)
target_compile_options(mf_demo PRIVATE ${MF_WARN})
target_link_libraries(mf_demo PRIVATE m)

add_executable(test_demo_plugin tests/test_demo_plugin.c src/plugins/demo/plugin.c)
target_include_directories(test_demo_plugin PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(test_demo_plugin PRIVATE m)
add_test(NAME demo_plugin COMMAND test_demo_plugin)

add_library(mf_charger_classic SHARED
    src/plugins/charger_classic/plugin.c
    src/plugins/charger_classic/probe.c
    src/classic/classic_codec.c)
target_include_directories(mf_charger_classic PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/classic)
set_target_properties(mf_charger_classic PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_charger_classic"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/classic_plugins)
target_compile_definitions(mf_charger_classic PRIVATE _GNU_SOURCE)
target_compile_options(mf_charger_classic PRIVATE ${MF_WARN_PT})

add_executable(test_classic_plugin tests/test_classic_plugin.c)
target_include_directories(test_classic_plugin PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(test_classic_plugin PRIVATE ${CMAKE_DL_LIBS})
set_target_properties(test_classic_plugin PROPERTIES
    BUILD_RPATH ${CMAKE_BINARY_DIR}/classic_plugins)
add_test(NAME classic_plugin COMMAND test_classic_plugin
    $<TARGET_FILE:fake_classic> $<TARGET_FILE:mf_charger_classic>)

add_library(mf_battery_xd SHARED
    src/plugins/battery_xd/plugin.c
    src/xd/bms_proto.c
    src/usb/usb_id.c)
target_include_directories(mf_battery_xd PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/xd
    ${CMAKE_SOURCE_DIR}/src/usb)
set_target_properties(mf_battery_xd PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_battery_xd"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/xd_plugins)
target_compile_definitions(mf_battery_xd PRIVATE _GNU_SOURCE)
target_compile_options(mf_battery_xd PRIVATE ${MF_WARN_PT})

add_executable(test_xd_proto src/xd/bms_proto.c tests/test_xd_proto.c)
target_include_directories(test_xd_proto PRIVATE ${CMAKE_SOURCE_DIR}/src/xd)
target_compile_definitions(test_xd_proto PRIVATE _GNU_SOURCE)
target_compile_options(test_xd_proto PRIVATE ${MF_WARN_PT})
add_test(NAME xd_proto COMMAND test_xd_proto)

add_executable(test_xd_plugin tests/test_xd_plugin.c src/xd/bms_proto.c)
target_include_directories(test_xd_plugin PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/xd)
target_link_libraries(test_xd_plugin PRIVATE ${CMAKE_DL_LIBS} util)
target_compile_definitions(test_xd_plugin PRIVATE _GNU_SOURCE)
target_compile_options(test_xd_plugin PRIVATE ${MF_WARN_PT})
set_target_properties(test_xd_plugin PROPERTIES
    BUILD_RPATH ${CMAKE_BINARY_DIR}/xd_plugins)
add_test(NAME xd_plugin COMMAND test_xd_plugin $<TARGET_FILE:mf_battery_xd>)

# weather.gov service plugin: libcurl (multi interface) + cJSON.  Built only
# when libcurl's development files are present (libcurl4-openssl-dev).
find_package(CURL)
if(CURL_FOUND)
    set_target_properties(mf_cjson PROPERTIES POSITION_INDEPENDENT_CODE ON)
    find_package(ZLIB REQUIRED)
    include(GNUInstallDirs)
    add_library(mf_service_weathergov SHARED
        src/plugins/service_weathergov/plugin.c
        src/plugins/service_weathergov/zcta.c)
    target_include_directories(mf_service_weathergov PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party/cJSON)
    target_link_libraries(mf_service_weathergov PRIVATE
        CURL::libcurl ZLIB::ZLIB mf_cjson m)
    target_compile_definitions(mf_service_weathergov PRIVATE
        MF_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/moon-flare")

    # ZIP table: parsing, unzip and lookup, without the network.
    add_executable(test_zcta tests/test_zcta.c
        src/plugins/service_weathergov/zcta.c)
    target_include_directories(test_zcta PRIVATE
        ${CMAKE_SOURCE_DIR}/src/plugins/service_weathergov)
    target_link_libraries(test_zcta PRIVATE ZLIB::ZLIB)
    target_compile_definitions(test_zcta PRIVATE
        MF_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME zcta COMMAND test_zcta)
    set_target_properties(mf_service_weathergov PROPERTIES
        PREFIX "lib" OUTPUT_NAME "mf_service_weathergov"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/weather_plugins)
    target_compile_definitions(mf_service_weathergov PRIVATE _GNU_SOURCE)
    target_compile_options(mf_service_weathergov PRIVATE ${MF_WARN})

    # Textbelt SMS service: a notification pathway (MF_CAP_NOTIFY).  Its
    # test runs the plugin against a fake Textbelt on 127.0.0.1.
    add_library(mf_service_textbelt SHARED
        src/plugins/service_textbelt/plugin.c
        src/textbelt/tb.c)
    target_include_directories(mf_service_textbelt PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party/cJSON
        ${CMAKE_SOURCE_DIR}/src/textbelt)
    target_link_libraries(mf_service_textbelt PRIVATE CURL::libcurl mf_cjson)
    set_target_properties(mf_service_textbelt PROPERTIES
        PREFIX "lib" OUTPUT_NAME "mf_service_textbelt"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/textbelt_plugins)
    target_compile_definitions(mf_service_textbelt PRIVATE _GNU_SOURCE)
    target_compile_options(mf_service_textbelt PRIVATE ${MF_WARN})
    add_executable(test_textbelt_plugin tests/test_textbelt_plugin.c)
    target_include_directories(test_textbelt_plugin PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party/cJSON)
    target_link_libraries(test_textbelt_plugin PRIVATE mf_cjson ${CMAKE_DL_LIBS})
    target_compile_options(test_textbelt_plugin PRIVATE ${MF_WARN})
    add_test(NAME textbelt_plugin
        COMMAND test_textbelt_plugin $<TARGET_FILE:mf_service_textbelt>)
else()
    message(STATUS "libcurl not found: skipping the weather.gov and Textbelt plugins")
endif()

# Textbelt's phone numbers, form bodies and replies; secret, action and
# read-only plugin fields in the daemon.  Neither needs the network.
add_executable(test_textbelt tests/test_textbelt.c src/textbelt/tb.c)
target_include_directories(test_textbelt PRIVATE
    ${CMAKE_SOURCE_DIR}/src/textbelt ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(test_textbelt PRIVATE mf_cjson)
target_compile_options(test_textbelt PRIVATE ${MF_WARN})
add_test(NAME textbelt COMMAND test_textbelt)

# The cell-low SMS watch: the decision is pure and the daemon glue runs
# against a stubbed device table.  No network, no daemon.
add_executable(test_cell_watch tests/test_cell_watch.c src/device/cell_watch.c)
target_include_directories(test_cell_watch PRIVATE
    ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/config ${CMAKE_SOURCE_DIR}/src/plugin
    ${CMAKE_SOURCE_DIR}/src/device ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(test_cell_watch PRIVATE mf_cjson)
target_compile_options(test_cell_watch PRIVATE ${MF_WARN})
add_test(NAME cell_watch COMMAND test_cell_watch)
add_executable(test_secret tests/test_secret.c src/rest/secret.c)
target_include_directories(test_secret PRIVATE
    ${CMAKE_SOURCE_DIR}/src/rest ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(test_secret PRIVATE mf_cjson)
target_compile_options(test_secret PRIVATE ${MF_WARN})
add_test(NAME secret COMMAND test_secret)

# Magnum Energy inverter network: a read-only RS-485 tap, ported from
# pymagnum (third_party/pymagnum).  Plugin, magtest-style dump tool, tests.
set(MF_MAGNUM_SRC
    src/magnum/mag_frame.c src/magnum/mag_decode.c src/magnum/mag_json.c)
add_library(mf_inverter_magnum SHARED
    src/plugins/inverter_magnum/plugin.c ${MF_MAGNUM_SRC}
    src/magnum/mag_tty.c src/usb/usb_id.c)
target_include_directories(mf_inverter_magnum PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/magnum
    ${CMAKE_SOURCE_DIR}/src/usb ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(mf_inverter_magnum PRIVATE mf_cjson m)
set_target_properties(mf_inverter_magnum PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_inverter_magnum"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/magnum_plugins)
target_compile_definitions(mf_inverter_magnum PRIVATE _GNU_SOURCE)
target_compile_options(mf_inverter_magnum PRIVATE ${MF_WARN})

add_executable(mf_magnum_dump tools/mf_magnum_dump.c ${MF_MAGNUM_SRC}
    src/magnum/mag_tty.c)
target_include_directories(mf_magnum_dump PRIVATE
    ${CMAKE_SOURCE_DIR}/src/magnum ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(mf_magnum_dump PRIVATE mf_cjson m)
target_compile_definitions(mf_magnum_dump PRIVATE _GNU_SOURCE)
target_compile_options(mf_magnum_dump PRIVATE ${MF_WARN})

add_executable(test_magnum tests/test_magnum.c ${MF_MAGNUM_SRC})
target_include_directories(test_magnum PRIVATE
    ${CMAKE_SOURCE_DIR}/src/magnum ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(test_magnum PRIVATE mf_cjson m)
target_compile_options(test_magnum PRIVATE ${MF_WARN})
add_test(NAME magnum COMMAND test_magnum)

add_executable(test_magnum_pty tests/test_magnum_pty.c)
target_include_directories(test_magnum_pty PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_link_libraries(test_magnum_pty PRIVATE mf_cjson ${CMAKE_DL_LIBS} util m)
target_compile_options(test_magnum_pty PRIVATE ${MF_WARN})
add_test(NAME magnum_pty
    COMMAND test_magnum_pty $<TARGET_FILE:mf_inverter_magnum>)
find_program(MF_VALGRIND valgrind)
if(MF_VALGRIND)
    add_test(NAME magnum_pty_valgrind
        COMMAND ${MF_VALGRIND} --quiet --error-exitcode=9 --leak-check=full
                --errors-for-leak-kinds=definite
                $<TARGET_FILE:test_magnum_pty> $<TARGET_FILE:mf_inverter_magnum> quick)
    if(TARGET mf_service_textbelt)
        add_test(NAME textbelt_plugin_valgrind
            COMMAND ${MF_VALGRIND} --quiet --error-exitcode=9 --leak-check=full
                    --errors-for-leak-kinds=definite
                    $<TARGET_FILE:test_textbelt_plugin>
                    $<TARGET_FILE:mf_service_textbelt>)
    endif()
endif()

add_library(mf_battery_jk SHARED
    src/plugins/battery_jk/plugin.c
    src/jk/jk_proto.c
    src/util/mf_fd.c)
target_include_directories(mf_battery_jk PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/jk ${CMAKE_SOURCE_DIR}/src/util)
set_target_properties(mf_battery_jk PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_battery_jk"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/jk_plugins)
target_compile_definitions(mf_battery_jk PRIVATE _GNU_SOURCE)
target_compile_options(mf_battery_jk PRIVATE ${MF_WARN_PT})

add_executable(fake_gatt tests/fake_gatt.c src/jk/jk_proto.c)
target_include_directories(fake_gatt PRIVATE ${CMAKE_SOURCE_DIR}/src/jk)
target_compile_definitions(fake_gatt PRIVATE _GNU_SOURCE)
target_compile_options(fake_gatt PRIVATE ${MF_WARN_PT})

add_executable(test_jk_plugin tests/test_jk_plugin.c)
target_include_directories(test_jk_plugin PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(test_jk_plugin PRIVATE ${CMAKE_DL_LIBS})
target_compile_definitions(test_jk_plugin PRIVATE _GNU_SOURCE)
target_compile_options(test_jk_plugin PRIVATE ${MF_WARN_PT})
set_target_properties(test_jk_plugin PROPERTIES
    BUILD_RPATH ${CMAKE_BINARY_DIR}/jk_plugins)
add_test(NAME jk_plugin COMMAND test_jk_plugin
    $<TARGET_FILE:fake_gatt> $<TARGET_FILE:mf_battery_jk>)

# Helpers (mf_gatt) inherit none of the daemon's descriptors, and the XD
# opens its port close-on-exec.
add_executable(test_fd tests/test_fd.c src/util/mf_fd.c src/xd/bms_proto.c)
target_include_directories(test_fd PRIVATE
    ${CMAKE_SOURCE_DIR}/src/util ${CMAKE_SOURCE_DIR}/src/xd)
target_compile_options(test_fd PRIVATE ${MF_WARN_PT})
add_test(NAME fd COMMAND test_fd)

add_executable(test_usb_id tests/test_usb_id.c src/usb/usb_id.c)
target_include_directories(test_usb_id PRIVATE ${CMAKE_SOURCE_DIR}/src/usb)
target_compile_definitions(test_usb_id PRIVATE _GNU_SOURCE)
target_compile_options(test_usb_id PRIVATE ${MF_WARN_PT})
add_test(NAME usb_id COMMAND test_usb_id)

add_executable(test_classic_discover tests/test_classic_discover.c)
target_include_directories(test_classic_discover PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(test_classic_discover PRIVATE ${CMAKE_DL_LIBS})
set_target_properties(test_classic_discover PROPERTIES
    BUILD_RPATH ${CMAKE_BINARY_DIR}/classic_plugins)
add_test(NAME classic_discover COMMAND test_classic_discover
    $<TARGET_FILE:fake_classic> $<TARGET_FILE:mf_charger_classic>)

add_library(mf_stub SHARED tests/stub_plugin.c)
target_include_directories(mf_stub PRIVATE ${CMAKE_SOURCE_DIR}/include)
set_target_properties(mf_stub PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_stub"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/stub_plugins)
target_compile_options(mf_stub PRIVATE ${MF_WARN})

# SQLite for history: the system's development package (libsqlite3-dev)
# when present; else the system library (libsqlite3.so.0) with the bundled
# header.  The bundled library is x86-64 only, a last resort for running
# from the build tree; installed, the daemon uses the system's.
pkg_check_modules(SQLITE3 QUIET IMPORTED_TARGET sqlite3)
set(MF_SQLITE_RPATH "")
if(SQLITE3_FOUND)
    set(MF_SQLITE_INC "")
    set(MF_SQLITE_LIB PkgConfig::SQLITE3)
else()
    set(MF_SQLITE_INC ${CMAKE_SOURCE_DIR}/third_party/sqlite/include)
    find_library(MF_SQLITE_SYSTEM NAMES sqlite3 libsqlite3.so.0)
    if(MF_SQLITE_SYSTEM)
        set(MF_SQLITE_LIB ${MF_SQLITE_SYSTEM})
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        set(MF_SQLITE_LIB ${CMAKE_SOURCE_DIR}/third_party/sqlite/lib/libsqlite3.so.0.8.6)
        set(MF_SQLITE_RPATH ${CMAKE_SOURCE_DIR}/third_party/sqlite/lib)
        message(WARNING "No system SQLite; using the bundled x86-64 library. "
                        "Hosts that run moonflared need libsqlite3.so.0 (libsqlite3-0).")
    else()
        message(FATAL_ERROR "SQLite not found: install libsqlite3-dev (Debian, "
                            "Ubuntu) or your distribution's SQLite development package.")
    endif()
endif()
message(STATUS "SQLite: ${MF_SQLITE_LIB}")

# Compile the history subsystem into the daemon and link SQLite so the
# poll loop can capture samples.
target_sources(moonflared PRIVATE ${CMAKE_SOURCE_DIR}/src/history/history.c)
target_include_directories(moonflared PRIVATE
    ${CMAKE_SOURCE_DIR}/src/history ${MF_SQLITE_INC})
target_link_libraries(moonflared PRIVATE ${MF_SQLITE_LIB})
set_target_properties(moonflared PROPERTIES BUILD_RPATH "${MF_SQLITE_RPATH}")

add_executable(test_history tests/test_history.c src/history/history.c)
target_include_directories(test_history PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/history ${MF_SQLITE_INC} third_party/cJSON)
target_link_libraries(test_history PRIVATE ${MF_SQLITE_LIB} mf_cjson)
set_target_properties(test_history PROPERTIES BUILD_RPATH "${MF_SQLITE_RPATH}")
add_test(NAME history COMMAND test_history)

add_executable(test_routes tests/test_routes.c src/rest/routes.c src/rest/secret.c src/rest/discover.c src/device/device.c src/plugin/loader.c src/config/config.c src/history/history.c src/system/system.c)
target_include_directories(test_routes PRIVATE
    ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/rest
    ${CMAKE_SOURCE_DIR}/src/device ${CMAKE_SOURCE_DIR}/src/plugin
    ${CMAKE_SOURCE_DIR}/src/config ${CMAKE_SOURCE_DIR}/src/history
    ${CMAKE_SOURCE_DIR}/include ${MF_SQLITE_INC})
target_link_libraries(test_routes PRIVATE mf_cjson ${CMAKE_DL_LIBS} ${MF_SQLITE_LIB})
add_test(NAME routes COMMAND test_routes)

add_executable(test_http_devices tests/test_http_devices.c)
target_compile_options(test_http_devices PRIVATE ${MF_WARN})
add_test(NAME http_devices COMMAND test_http_devices
    $<TARGET_FILE:moonflared> $<TARGET_FILE_DIR:mf_demo>)

add_executable(test_loader tests/test_loader.c src/plugin/loader.c)
target_include_directories(test_loader PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/plugin)
target_link_libraries(test_loader PRIVATE ${CMAKE_DL_LIBS})
add_test(NAME loader COMMAND test_loader $<TARGET_FILE_DIR:mf_stub>)
# The same stub built like a pre-0.3.0 plugin (short ops entries).
add_library(mf_stub_old SHARED tests/stub_plugin.c)
target_include_directories(mf_stub_old PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(mf_stub_old PRIVATE MF_STUB_OLD_ABI)
set_target_properties(mf_stub_old PROPERTIES
    PREFIX "lib" OUTPUT_NAME "mf_stub"
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/stub_old_plugins)
add_test(NAME loader_old_abi
         COMMAND test_loader $<TARGET_FILE_DIR:mf_stub_old> old)

add_executable(fake_classic tests/fake_classic.c)
target_compile_options(fake_classic PRIVATE ${MF_WARN})

add_executable(test_fake_classic tests/test_fake_classic.c src/classic/classic_codec.c)
target_include_directories(test_fake_classic PRIVATE src/classic src)
add_test(NAME fake_classic COMMAND test_fake_classic $<TARGET_FILE:fake_classic>)

add_executable(test_http_core tests/test_http_core.c)
target_compile_options(test_http_core PRIVATE ${MF_WARN})
add_test(NAME http_core COMMAND test_http_core $<TARGET_FILE:moonflared>)

add_executable(mf_gatt src/gatt/mf_gatt.c)
target_compile_definitions(mf_gatt PRIVATE _GNU_SOURCE)
target_compile_options(mf_gatt PRIVATE ${MF_WARN})
target_link_libraries(mf_gatt PRIVATE PkgConfig::LIBSYSTEMD)
add_test(NAME mf_gatt_help COMMAND mf_gatt --help)

add_test(NAME moonflared_help COMMAND moonflared --help)
add_test(NAME moonflare_help COMMAND moonflare --help)

# moonflare-cli without a daemon (port 9 refuses): the help text, --list's
# argument, and an MCP session -- the tools list, the pre-0.9.0 tool names
# still answering, and calls without "arguments".
add_test(NAME moonflare_cli_help COMMAND moonflare-cli --help)
set_tests_properties(moonflare_cli_help PROPERTIES
    PASS_REGULAR_EXPRESSION "list modules")
add_test(NAME moonflare_cli_list_arg
    COMMAND moonflare-cli --connect 127.0.0.1:9 --list gadgets)
set_tests_properties(moonflare_cli_list_arg PROPERTIES
    PASS_REGULAR_EXPRESSION "--list takes \"modules\" or \"drivers\"")
set(MF_CLI_MCP_RUN
    "$<TARGET_FILE:moonflare-cli> --mcp --connect 127.0.0.1:9 --timeout 1 < ${CMAKE_SOURCE_DIR}/tests/cli_mcp_session.jsonl")
add_test(NAME moonflare_cli_mcp COMMAND sh -c "${MF_CLI_MCP_RUN}")
set_tests_properties(moonflare_cli_mcp PROPERTIES
    PASS_REGULAR_EXPRESSION "\"list_modules\".*\"query_module\".*\"module_history\".*\"status\".*failed to fetch modules.*missing required parameter: id.*missing required parameter: id"
    FAIL_REGULAR_EXPRESSION "unknown tool|\"list_devices\"|\"query_device\"|\"device_history\"")
if(MF_VALGRIND)
    add_test(NAME moonflare_cli_mcp_valgrind
        COMMAND sh -c "${MF_VALGRIND} --quiet --error-exitcode=9 --leak-check=full --errors-for-leak-kinds=definite ${MF_CLI_MCP_RUN}")
endif()

add_executable(test_tui_layout tests/test_tui_layout.c src/tui/layout.c)
target_include_directories(test_tui_layout PRIVATE ${CMAKE_SOURCE_DIR}/src/tui)
target_compile_options(test_tui_layout PRIVATE ${MF_WARN})
add_test(NAME tui_layout COMMAND test_tui_layout)

add_executable(test_phantom tests/test_phantom.c src/phantom/average.c)
target_include_directories(test_phantom PRIVATE ${CMAKE_SOURCE_DIR}/src/phantom
    ${CMAKE_SOURCE_DIR}/third_party/cJSON)
target_compile_options(test_phantom PRIVATE ${MF_WARN})
target_link_libraries(test_phantom PRIVATE mf_cjson m)
add_test(NAME phantom COMMAND test_phantom)

add_executable(test_system tests/test_system.c src/system/system.c)
target_include_directories(test_system PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_system PRIVATE ${MF_WARN})
target_link_libraries(test_system PRIVATE m)
add_test(NAME system COMMAND test_system)

add_executable(test_tui_http tests/test_tui_http.c src/tui/http_client.c)
target_include_directories(test_tui_http PRIVATE ${CMAKE_SOURCE_DIR}/src/tui)
target_compile_definitions(test_tui_http PRIVATE _GNU_SOURCE)
target_compile_options(test_tui_http PRIVATE ${MF_WARN})
add_test(NAME tui_http COMMAND test_tui_http)

add_test(NAME moonflare_dump COMMAND moonflare --dump-layout)
add_test(NAME moonflare_dump_pack COMMAND moonflare --dump-layout pack)
add_test(NAME moonflare_dump_charger COMMAND moonflare --dump-layout charger)
add_test(NAME moonflare_dump_inverter COMMAND moonflare --dump-layout inverter)
set_tests_properties(moonflare_dump_inverter PROPERTIES
    PASS_REGULAR_EXPRESSION "Inverter.*Power History")

install(TARGETS moonflared moonflare moonflare-cli
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS mf_gatt RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})
install(TARGETS mf_magnum_dump RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS mf_charger_classic mf_battery_xd mf_battery_jk mf_inverter_magnum
        LIBRARY DESTINATION ${MF_PLUGIN_SUBDIR})
if(TARGET mf_service_textbelt)
    install(TARGETS mf_service_textbelt LIBRARY DESTINATION ${MF_PLUGIN_SUBDIR})
endif()
if(TARGET mf_service_weathergov)
    install(TARGETS mf_service_weathergov LIBRARY DESTINATION ${MF_PLUGIN_SUBDIR})
    install(FILES data/zcta.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/moon-flare)
endif()
# The demo plugin fakes a battery and a charger for development.  Keep it
# out of production plugin dirs unless asked for.
option(MF_INSTALL_DEMO "Install the demo plugin (libmf_demo.so)" OFF)
if(MF_INSTALL_DEMO)
    install(TARGETS mf_demo LIBRARY DESTINATION ${MF_PLUGIN_SUBDIR})
endif()
# The TUI's own libvdk, under its soname, so the installed moonflare-tui
# runs without libviper installed system-wide.  The daemon loads only
# libmf_*.so from this directory.
install(PROGRAMS "${_mf_vdk_real}" DESTINATION ${MF_PLUGIN_SUBDIR}
        RENAME "libvdk.so.${LIBVIPER_SOVERSION}")

# The systemd unit, installed as an example (never enabled).  It runs the
# daemon as MF_SERVICE_USER (default: whoever configured the build) with
# the serial-port and Bluetooth groups this system has.
set(_mf_user "$ENV{USER}")
if(NOT _mf_user)
    set(_mf_user root)
endif()
set(MF_SERVICE_USER "${_mf_user}" CACHE STRING "User that moonflared.service runs the daemon as")
if(NOT DEFINED MF_SERVICE_GROUPS)
    set(_mf_groups "")
    foreach(_mf_group dialout uucp bluetooth)
        # uucp owns serial ports where dialout does not exist (Arch, SUSE).
        if(_mf_group STREQUAL "uucp" AND "dialout" IN_LIST _mf_groups)
            continue()
        endif()
        execute_process(COMMAND getent group ${_mf_group}
                        RESULT_VARIABLE _mf_rc OUTPUT_QUIET ERROR_QUIET)
        if(_mf_rc EQUAL 0)
            list(APPEND _mf_groups ${_mf_group})
        endif()
    endforeach()
    string(REPLACE ";" " " _mf_groups "${_mf_groups}")
    set(MF_SERVICE_GROUPS "${_mf_groups}" CACHE STRING
        "Supplementary groups for moonflared.service (serial ports, Bluetooth)")
endif()
if(MF_SERVICE_GROUPS)
    set(MF_SERVICE_GROUPS_LINE "SupplementaryGroups=${MF_SERVICE_GROUPS}")
else()
    set(MF_SERVICE_GROUPS_LINE "")
endif()
configure_file(contrib/moonflared.service.in moonflared.service @ONLY)
message(STATUS "moonflared.service: User=${MF_SERVICE_USER} ${MF_SERVICE_GROUPS_LINE}")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/moonflared.service
        DESTINATION ${CMAKE_INSTALL_DATADIR}/moon-flare)
install(FILES etc/moonflared.json.example etc/moonflare.json.example
        DESTINATION ${CMAKE_INSTALL_DATADIR}/moon-flare)
