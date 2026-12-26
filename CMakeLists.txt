cmake_minimum_required(VERSION 3.16)

option(USE_VCPKG "Use bundled vcpkg toolchain" ON)
option(ENABLE_LOTTIE "Build with rlottie for Lottie sticker playback" ON)
option(FFMPEG_FROM_VCPKG "Build ffmpeg from source through vcpkg and link it statically" OFF)

# Must happen before project()
if(USE_VCPKG AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vcpkg/scripts/buildsystems/vcpkg.cmake"
        CACHE STRING "Vcpkg toolchain file")
endif()

if(ENABLE_LOTTIE)
    list(APPEND VCPKG_MANIFEST_FEATURES "lottie")
endif()
if(FFMPEG_FROM_VCPKG)
    list(APPEND VCPKG_MANIFEST_FEATURES "ffmpeg")
endif()

project(acheron LANGUAGES CXX)

include(qt.cmake)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTORCC ON)

option(BUILD_TESTS "Build test targets" ON)
option(ENABLE_VOICE "Build with voice/audio support" ON)
option(ENABLE_RNNOISE "Build with RNNoise noise suppression (requires ENABLE_VOICE)" ON)
option(ENABLE_RNNOISE_RTCD "Use RNNoise x86 runtime SIMD dispatch (SSE4.1/AVX2)" ON)
option(ENABLE_FFMPEG "Build with ffmpeg/libav video playback support" ON)
option(ENABLE_VIDEO "Build with cameras and screen shares in calls, watched and sent (requires ENABLE_VOICE and ENABLE_FFMPEG)" ON)
option(ALLOW_PLAIN_CURL "Permit building against plain libcurl without curl-impersonate" OFF)
if(BUILD_TESTS)
    enable_testing()
endif()

find_package(CURL REQUIRED)
if(NOT TARGET CURL::libcurl AND TARGET CURL::libcurl-impersonate)
    add_library(CURL::libcurl INTERFACE IMPORTED)
    set_target_properties(CURL::libcurl PROPERTIES
        INTERFACE_LINK_LIBRARIES CURL::libcurl-impersonate
        INTERFACE_INCLUDE_DIRECTORIES "${CURL_INCLUDE_DIRS}")
endif()
# FindCURL adds what pkg-config says of the system's own libcurl to whichever library was named.
# beside curl-impersonate that is a second libcurl in the program, and requests go to either
if(CURL_LIBRARY MATCHES "impersonate")
    get_target_property(_curl_links CURL::libcurl INTERFACE_LINK_LIBRARIES)
    if(_curl_links)
        list(FILTER _curl_links EXCLUDE REGEX "(^|/)(lib)?curl(\\.[a-z0-9.]+)?$")
        set_property(TARGET CURL::libcurl PROPERTY INTERFACE_LINK_LIBRARIES "${_curl_links}")
    endif()
endif()
find_package(OpenSSL REQUIRED)
if(ENABLE_VOICE)
    if(USE_VCPKG)
        find_package(unofficial-sodium CONFIG REQUIRED)
        find_package(Opus CONFIG REQUIRED)

        set(SODIUM_TARGET unofficial-sodium::sodium)
        set(OPUS_TARGET Opus::opus)
    else()
        find_package(PkgConfig REQUIRED)

        pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
        pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)

        set(SODIUM_TARGET PkgConfig::SODIUM)
        set(OPUS_TARGET PkgConfig::OPUS)
    endif()
endif()

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Gui Widgets Svg Network Sql Test LinguistTools)
find_package(Qt${QT_VERSION_MAJOR}
    COMPONENTS
        Core
        Gui
        Widgets
        Svg
        Network
        Sql
        Concurrent
        Test
        LinguistTools
)
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS ZlibPrivate QUIET)
qt_standard_project_setup(I18N_TRANSLATED_LANGUAGES en)

# If Qt::ZlibPrivate is not available, create a QtZlib compatibility include
# directory so that #include <QtZlib/zlib.h> resolves using system zlib.
if(NOT TARGET Qt::ZlibPrivate)
    find_package(ZLIB REQUIRED)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/qtzlib-compat/QtZlib")
    file(WRITE "${CMAKE_BINARY_DIR}/qtzlib-compat/QtZlib/zlib.h" "#include <zlib.h>\n")
    file(WRITE "${CMAKE_BINARY_DIR}/qtzlib-compat/QtZlib/zconf.h" "#include <zconf.h>\n")
    add_library(QtZlibCompat INTERFACE)
    target_include_directories(QtZlibCompat INTERFACE
        "${CMAKE_BINARY_DIR}/qtzlib-compat"
        ${ZLIB_INCLUDE_DIRS}
    )
    target_link_libraries(QtZlibCompat INTERFACE ZLIB::ZLIB)
endif()

find_package(Qt${QT_VERSION_MAJOR}Keychain QUIET)
if(Qt${QT_VERSION_MAJOR}Keychain_FOUND)
    message(STATUS "Using system-installed QtKeychain")
else()
    message(STATUS "System QtKeychain not found, using vendored submodule")
    if(QT_VERSION_MAJOR EQUAL 6)
        set(BUILD_WITH_QT6 ON CACHE BOOL "" FORCE)
    else()
        set(BUILD_WITH_QT6 OFF CACHE BOOL "" FORCE)
    endif()
    set(BUILD_TEST_APPLICATION OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_TRANSLATIONS OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    add_subdirectory(vendor/qtkeychain EXCLUDE_FROM_ALL)
endif()

if(ENABLE_VOICE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    find_package(MLSPP QUIET)
    if(NOT TARGET MLSPP::mlspp)
        message(STATUS "mlspp not found, using subproject")
        set(DISABLE_GREASE ON CACHE BOOL "" FORCE)
        set(TESTING OFF CACHE BOOL "" FORCE)
        set(MLS_CXX_NAMESPACE "mlspp" CACHE STRING "" FORCE)
        set(CMAKE_EXPORT_PACKAGE_REGISTRY OFF CACHE BOOL "" FORCE)
        add_subdirectory(vendor/mlspp EXCLUDE_FROM_ALL)
        if(NOT TARGET MLSPP::mlspp)
            add_library(MLSPP::mlspp ALIAS mlspp)
        endif()
        if(NOT TARGET MLSPP::hpke)
            add_library(MLSPP::hpke ALIAS hpke)
        endif()
        set(MLSPP_FOUND TRUE CACHE BOOL "" FORCE)
        # Write a shim config so libdave's find_dependency(MLSPP) finds this
        # instead of the broken build-tree config that add_subdirectory generates
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/mlspp-shim/MLSPPConfig.cmake"
            "set(MLSPP_FOUND TRUE)\n")
        set(MLSPP_DIR "${CMAKE_CURRENT_BINARY_DIR}/mlspp-shim" CACHE PATH "" FORCE)
    else()
        message(STATUS "Found system mlspp")
    endif()

    # Prevent find_package from finding mlspp's broken build-tree config via registry
    set(CMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY ON)
    # libdave (Discord Audio/Video E2E Encryption)
    set(TESTING OFF CACHE BOOL "" FORCE)
    set(PERSISTENT_KEYS OFF CACHE BOOL "" FORCE)
    # Prevent libdave's own vcpkg manifest from being processed; our
    # project-level vcpkg.json already provides all required packages.
    set(VCPKG_MANIFEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH "" FORCE)
    add_subdirectory(vendor/libdave/cpp EXCLUDE_FROM_ALL)
endif()

# find or build rnnoise
include(rnnoise.cmake)

include(ffmpeg.cmake)
# HardwareDevices.hpp dlopens libva, and older glibc keeps dlopen in libdl
if(TARGET ffmpeg AND UNIX AND CMAKE_DL_LIBS)
    target_link_libraries(ffmpeg INTERFACE ${CMAKE_DL_LIBS})
endif()
include(linuxcapture.cmake)

include(lottie.cmake)

set(ACHERON_HAVE_VIDEO OFF)
set(QT_OPENGL_LIBRARIES "")
if(ENABLE_VIDEO AND ENABLE_VOICE AND TARGET ffmpeg)
    set(ACHERON_HAVE_VIDEO ON)
    # Qt 5 keeps OpenGL in Gui and Widgets
    if(QT_VERSION_MAJOR GREATER_EQUAL 6)
        find_package(Qt6 QUIET COMPONENTS OpenGL)
        if(NOT TARGET Qt6::OpenGL)
            message(FATAL_ERROR
                "ENABLE_VIDEO is on but Qt's OpenGL module was not found. It comes with Qt's "
                "base; on Linux it also needs the OpenGL development headers. Configure with "
                "-DENABLE_VIDEO=OFF to build without cameras and screen shares.")
        endif()
        set(QT_OPENGL_LIBRARIES Qt6::OpenGL)
    endif()
    message(STATUS "Cameras and screen shares: on")
elseif(ENABLE_VIDEO)
    message(STATUS "Cameras and screen shares: off, as they need ENABLE_VOICE and ENABLE_FFMPEG")
else()
    message(STATUS "Cameras and screen shares: off")
endif()

include(sources.cmake)

if(ENABLE_VOICE)
    add_library(acheron_media STATIC ${MEDIA_ENGINE_SOURCES})
    target_include_directories(acheron_media PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(acheron_media PUBLIC NOMINMAX)
    target_link_libraries(acheron_media PUBLIC Qt::Core Qt::Gui Qt::Widgets Qt::Network CURL::libcurl ${SODIUM_TARGET} ${OPUS_TARGET} libdave MLSPP::mlspp)
    if(ACHERON_HAVE_VIDEO)
        target_include_directories(acheron_media PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/vendor/miniaudio")
        target_compile_definitions(acheron_media PUBLIC ACHERON_HAVE_FFMPEG)
        target_link_libraries(acheron_media PUBLIC ffmpeg linuxcapture ${QT_OPENGL_LIBRARIES})
        if(WIN32)
            target_link_libraries(acheron_media PUBLIC ole32 dwmapi)
        endif()
    endif()
endif()

find_package(unofficial-nayuki-qr-code-generator CONFIG QUIET)
if(TARGET unofficial::nayuki-qr-code-generator::nayuki-qr-code-generator)
    message(STATUS "Using installed nayuki-qr-code-generator")
else()
    message(STATUS "nayuki-qr-code-generator not found, using vendored version")
    list(APPEND PROJECT_SOURCES vendor/qrcodegen/cpp/qrcodegen.cpp)
endif()

qt_add_executable(${PROJECT_NAME} ${PROJECT_SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE vendor/emoji-segmenter)
if(TARGET unofficial::nayuki-qr-code-generator::nayuki-qr-code-generator)
    target_link_libraries(${PROJECT_NAME} PRIVATE unofficial::nayuki-qr-code-generator::nayuki-qr-code-generator)
else()
    target_include_directories(${PROJECT_NAME} PRIVATE vendor/qrcodegen/cpp)
endif()

# system idle time, screen lock and sleep for Core/Presence/IdleMonitor; linux falls back to acheron's own windows without dbus
if(WIN32)
    set(IDLE_MONITOR_LIBS wtsapi32)
elseif(APPLE)
    set(IDLE_MONITOR_LIBS "-framework CoreGraphics")
elseif(UNIX)
    find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS DBus)
    if(TARGET Qt::DBus)
        target_link_libraries(${PROJECT_NAME} PRIVATE Qt::DBus)
        target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_IDLE_DBUS)
    endif()
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE ${IDLE_MONITOR_LIBS})

if(BUILD_TESTS)
    include(tests.cmake)
endif()

set(_translated_targets ${PROJECT_NAME})
if(TARGET acheron_media)
    list(APPEND _translated_targets acheron_media)
endif()
qt_add_translations(${PROJECT_NAME} SOURCE_TARGETS ${_translated_targets})

get_property(_acheron_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_acheron_target ${_acheron_targets})
    get_target_property(_acheron_target_type ${_acheron_target} TYPE)
    if(NOT _acheron_target_type STREQUAL "EXECUTABLE" AND NOT _acheron_target STREQUAL "acheron_media")
        continue()
    endif()
    if(MSVC)
        # /ZI's extra sections push Client.cpp past the object file limit
        target_compile_options(${_acheron_target} PRIVATE $<$<CONFIG:Debug>:/ZI> $<$<CONFIG:Debug>:/bigobj> $<$<NOT:$<CONFIG:Debug>>:/Zi> /utf-8)
        if(_acheron_target_type STREQUAL "EXECUTABLE")
            target_link_options(${_acheron_target} PRIVATE $<$<CONFIG:Debug>:/INCREMENTAL>)
        endif()
        if(QT_VERSION_MAJOR LESS 6)
            target_compile_options(${_acheron_target} PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/qt5_compat.h")
        endif()
    elseif(QT_VERSION_MAJOR LESS 6)
        target_compile_options(${_acheron_target} PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/src/qt5_compat.h")
    endif()
endforeach()

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

set_target_properties(${PROJECT_NAME}
    PROPERTIES
        WIN32_EXECUTABLE TRUE
)

target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX)
if(NOT ENABLE_VOICE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_NO_VOICE)
endif()

target_link_libraries(${PROJECT_NAME}
    PUBLIC
        Qt::Core
        Qt::Gui
        Qt::Widgets
        Qt::Svg
        Qt::Network
        Qt::Sql
        Qt::Concurrent
        CURL::libcurl
    PRIVATE
        qt${QT_VERSION_MAJOR}keychain
        OpenSSL::Crypto
)
# exported from the program, a static OpenSSL is what the system libssl Qt loads would bind to, not its own libcrypto
if(UNIX AND NOT APPLE AND OPENSSL_CRYPTO_LIBRARY MATCHES "\\.a$")
    target_link_options(${PROJECT_NAME} PRIVATE "LINKER:--exclude-libs,libcrypto.a:libssl.a")
endif()
if(ENABLE_VOICE)
    target_link_libraries(${PROJECT_NAME} PRIVATE acheron_media)

    if(ENABLE_RNNOISE)
        target_link_libraries(${PROJECT_NAME} PRIVATE rnnoise)
        target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HAVE_RNNOISE)
    endif()
endif()
if(ENABLE_VOICE OR TARGET ffmpeg)
    target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor/miniaudio")
    target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HAVE_MINIAUDIO)
endif()
if(TARGET ffmpeg)
    target_link_libraries(${PROJECT_NAME} PRIVATE ffmpeg)
    target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HAVE_FFMPEG)
endif()
if(ACHERON_HAVE_VIDEO)
    target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HAVE_VIDEO)
endif()
if(TARGET lottie)
    target_link_libraries(${PROJECT_NAME} PRIVATE lottie)
    target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HAVE_RLOTTIE)
endif()
if(TARGET Qt::ZlibPrivate)
    target_link_libraries(${PROJECT_NAME} PRIVATE Qt::ZlibPrivate)
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE QtZlibCompat)
endif()
target_precompile_headers(${PROJECT_NAME} PUBLIC src/pch.h)

# global hotkeys for the voice toggles and push-to-talk (UI/GlobalHotkeys.cpp): Carbon on macOS; on
# Linux an X11 key grab needs libxcb, X11 push-to-talk libxcb-xinput, and Wayland's GlobalShortcuts
# portal Qt DBus, each optional
if(ENABLE_VOICE)
    if(APPLE)
        target_link_libraries(${PROJECT_NAME} PRIVATE "-framework Carbon")
    elseif(UNIX)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(HOTKEYS_XCB QUIET IMPORTED_TARGET xcb)
            if(TARGET PkgConfig::HOTKEYS_XCB)
                target_link_libraries(${PROJECT_NAME} PRIVATE PkgConfig::HOTKEYS_XCB)
                target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HOTKEYS_XCB)
            endif()
            pkg_check_modules(HOTKEYS_XINPUT QUIET IMPORTED_TARGET xcb-xinput)
            if(TARGET PkgConfig::HOTKEYS_XCB AND TARGET PkgConfig::HOTKEYS_XINPUT)
                target_link_libraries(${PROJECT_NAME} PRIVATE PkgConfig::HOTKEYS_XINPUT)
                target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HOTKEYS_XINPUT)
            endif()
        endif()
        find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS DBus)
        if(TARGET Qt::DBus)
            target_sources(${PROJECT_NAME} PRIVATE src/UI/GlobalHotkeysPortal.cpp)
            target_link_libraries(${PROJECT_NAME} PRIVATE Qt::DBus)
            target_compile_definitions(${PROJECT_NAME} PRIVATE ACHERON_HOTKEYS_PORTAL)
        endif()
    endif()
endif()

include(CheckCXXSymbolExists)
get_target_property(_curl_incs CURL::libcurl INTERFACE_INCLUDE_DIRECTORIES)
if(_curl_incs)
    set(CMAKE_REQUIRED_INCLUDES ${_curl_incs})
endif()
set(_curl_saved_target_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
check_cxx_symbol_exists(curl_easy_impersonate "curl/curl.h" HAS_CURL_IMPERSONATE)
set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_curl_saved_target_type}")
unset(CMAKE_REQUIRED_INCLUDES)

if(HAS_CURL_IMPERSONATE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE IS_CURL_IMPERSONATE)
    # CurlUtils.cpp lives in acheron_media when voice is on
    if(TARGET acheron_media)
        target_compile_definitions(acheron_media PRIVATE IS_CURL_IMPERSONATE)
    endif()
elseif(ALLOW_PLAIN_CURL)
    message(WARNING "curl_easy_impersonate not found, building against plain libcurl")
else()
    message(FATAL_ERROR
        "curl_easy_impersonate not found in the curl headers at:\n"
        "  ${_curl_incs}\n"
        "Point CURL_INCLUDE_DIR at curl-impersonate's headers, or pass "
        "-DALLOW_PLAIN_CURL=ON to build against plain libcurl anyway.")
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/certs/cacert.pem")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/certs"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/certs/cacert.pem"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/certs/cacert.pem"
        COMMENT "Copying cacert.pem to build directory"
    )
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/TwemojiCOLRv0.ttf")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/TwemojiCOLRv0.ttf"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/fonts/TwemojiCOLRv0.ttf"
        COMMENT "Copying TwemojiCOLRv0.ttf to build directory"
    )
endif()

if(FFMPEG_RUNTIME_DLLS)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${FFMPEG_RUNTIME_DLLS}
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        COMMENT "Copying ffmpeg runtime libraries to build directory"
    )
endif()

# curl-impersonate's windows release keeps its dll beside the import library
if(WIN32 AND CURL_LIBRARY MATCHES "_imp\\.lib$")
    string(REGEX REPLACE "_imp\\.lib$" ".dll" _curl_runtime_dll "${CURL_LIBRARY}")
    if(EXISTS "${_curl_runtime_dll}")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_curl_runtime_dll}" "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
            COMMENT "Copying curl-impersonate runtime library to build directory"
        )
    endif()
endif()

include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(UNIX AND NOT APPLE)
    install(FILES resources/desktop/io.github.ouwou.acheron.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
    )
    install(FILES acheron.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME io.github.ouwou.acheron.svg
    )
endif()
