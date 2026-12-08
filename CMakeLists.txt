cmake_minimum_required(VERSION 3.26)
project(Tori VERSION 0.1.0 LANGUAGES CXX)

if (WIN32)
    enable_language(RC)
elseif (NOT (UNIX AND NOT APPLE))
    message(FATAL_ERROR "Tori supports Windows and Linux only")
endif ()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

foreach (OUTPUTCONFIG ${CMAKE_CONFIGURATION_TYPES})
    string(TOUPPER ${OUTPUTCONFIG} OUTPUTCONFIG)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${OUTPUTCONFIG} ${CMAKE_BINARY_DIR}/bin)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${OUTPUTCONFIG} ${CMAKE_BINARY_DIR}/lib)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${OUTPUTCONFIG} ${CMAKE_BINARY_DIR}/lib)
endforeach ()

option(TORI_BUILD_TESTS "Build the ToriCore unit tests" ON)

# Builds against a local XenUI checkout instead of fetching it, while XenUI changes are still unpushed:
#   cmake --preset debug -DTORI_XENUI_DIR=C:/path/to/XenUI
#   cmake --preset linux-debug -DTORI_XENUI_DIR=$HOME/path/to/XenUI
set(TORI_XENUI_DIR "" CACHE PATH "Local XenUI checkout to build against instead of fetching one")
if (TORI_XENUI_DIR)
    set(FETCHCONTENT_SOURCE_DIR_XENUI "${TORI_XENUI_DIR}" CACHE PATH "" FORCE)
else ()
    unset(FETCHCONTENT_SOURCE_DIR_XENUI CACHE)
endif ()

include(FetchContent)
FetchContent_Declare(XenUI
        GIT_REPOSITORY https://github.com/jakerieger/XenUI.git
        GIT_TAG master
)
set(XENUI_BUILD_TESTS OFF)
set(XENUI_BUILD_SHOWCASE OFF)
set(XENUI_BUILD_EXAMPLES OFF)
FetchContent_MakeAvailable(XenUI)

if (NOT WIN32)
    find_package(Threads REQUIRED)
    find_package(OpenSSL 3.0 REQUIRED)  # TLS for https trackers and the update check, and SHA-1
    find_package(SDL3 REQUIRED CONFIG)  # Already XenUI's; Tori uses it for message boxes and the app ID
endif ()

# Warnings for C++ only: the resource compiler shares the targets' options and doesn't know these
if (MSVC)
    set(TORI_WARNINGS $<$<COMPILE_LANGUAGE:CXX>:/W4>)
else ()
    # Missing field initializers are the point of designated initializers, used throughout
    set(TORI_WARNINGS -Wall -Wextra -Wno-missing-field-initializers)
endif ()

# BitTorrent engine, as ToriCore.dll or libToriCore.so. Must not depend on XenUI so it can be tested headless.
# The version, in project() above, as macros for both C++ (Core/Version.hpp) and the resource compiler
configure_file(Resource/ToriVersion.h.in "${CMAKE_BINARY_DIR}/Generated/ToriVersion.h" @ONLY)

add_library(ToriCore SHARED
        Source/Core/Bencode.cpp
        Source/Core/Bitfield.cpp
        Source/Core/Encoding.cpp
        Source/Core/FileIO.cpp
        Source/Core/Format.cpp
        Source/Core/InfoHash.cpp
        Source/Core/PeerId.cpp
        Source/Core/Random.cpp
        Source/Core/RateMeter.cpp
        Source/Core/Sha1.cpp
        Source/Core/TorrentTypes.cpp
        Source/Core/System.cpp
        Source/Core/Utf8.cpp
        Source/Dht/DhtNode.cpp
        Source/Dht/Krpc.cpp
        Source/Dht/RoutingTable.cpp
        Source/Engine/Choker.cpp
        Source/Engine/PiecePicker.cpp
        Source/Engine/ResumeData.cpp
        Source/Engine/Session.cpp
        Source/Engine/Torrent.cpp
        Source/Meta/MagnetUri.cpp
        Source/Meta/Metainfo.cpp
        Source/Meta/TorrentCreator.cpp
        Source/Net/Endpoint.cpp
        Source/Net/Socket.cpp
        Source/Peer/Extensions.cpp
        Source/Peer/Messages.cpp
        Source/Peer/PeerConnection.cpp
        Source/Storage/FileStorage.cpp
        Source/Storage/PieceVerifier.cpp
        Source/Tracker/Announcer.cpp
        Source/Tracker/HttpTracker.cpp
        Source/Tracker/UdpTracker.cpp
)
target_include_directories(ToriCore PUBLIC Source "${CMAKE_BINARY_DIR}/Generated")
target_compile_options(ToriCore PRIVATE ${TORI_WARNINGS})
if (WIN32)
    target_sources(ToriCore PRIVATE Resource/ToriCore.rc Source/Net/HttpWin32.cpp)
    target_compile_definitions(ToriCore PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
    # C++ only: the resource compiler shares the targets' options and doesn't know these
    target_compile_options(ToriCore PUBLIC $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    target_link_libraries(ToriCore PUBLIC ws2_32 bcrypt winhttp shell32)
    # Every function is exported, so the app, ToriCli and the tests all use the same engine code
    set_target_properties(ToriCore PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
else ()
    target_sources(ToriCore PRIVATE Source/Net/HttpPosix.cpp)
    target_link_libraries(ToriCore PUBLIC Threads::Threads PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif ()

add_executable(Tori WIN32
        Source/main.cpp
        Source/UI/Actions.cpp
        Source/UI/CrashLog.cpp
        Source/UI/Details.cpp
        Source/UI/Dialogs.cpp
        Source/UI/Instance.cpp
        Source/UI/Menus.cpp
        Source/UI/Model.cpp
        Source/UI/Root.cpp
        Source/UI/StatusBar.cpp
        Source/UI/TorrentList.cpp
        Source/UI/Updates.cpp
)
target_include_directories(Tori PRIVATE Resource)
target_compile_options(Tori PRIVATE ${TORI_WARNINGS})
target_link_libraries(Tori PRIVATE ToriCore XenUI::XenUI)

if (WIN32)
    target_sources(Tori PRIVATE Resource/Tori.rc Source/UI/PlatformWin32.cpp)
    target_link_options(Tori PRIVATE /ENTRY:mainCRTStartup)
    target_link_libraries(Tori PRIVATE shell32 ole32 dbghelp)

    add_custom_command(TARGET Tori POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different $<TARGET_RUNTIME_DLLS:Tori> $<TARGET_FILE_DIR:Tori>
            COMMAND_EXPAND_LISTS
    )
else ()
    # The title bar logo, compiled in, since Linux executables have no resources
    file(READ Resource/logo.svg TORI_LOGO_SVG)
    configure_file(Resource/ToriLogo.hpp.in "${CMAKE_BINARY_DIR}/Generated/ToriLogo.hpp" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS Resource/logo.svg)

    target_sources(Tori PRIVATE Source/UI/PlatformLinux.cpp)
    target_link_libraries(Tori PRIVATE SDL3::SDL3)
    # Exports the executable's own symbols, so the crash log's backtraces can name its functions
    set_target_properties(Tori PROPERTIES ENABLE_EXPORTS ON INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")

    # The window icon, found beside the executable (or in share/tori once installed)
    add_custom_command(TARGET Tori POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/Resource/icon.ico"
            "$<TARGET_FILE_DIR:Tori>/tori.ico"
    )
endif ()

# Headless driver for checking real-world downloads
add_executable(ToriCli Tools/ToriCli.cpp)
target_compile_options(ToriCli PRIVATE ${TORI_WARNINGS})
target_link_libraries(ToriCli PRIVATE ToriCore)
if (WIN32)
    target_link_libraries(ToriCli PRIVATE shell32)
else ()
    set_target_properties(ToriCli PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif ()

if (UNIX)
    # cmake --install build/linux-release --prefix ~/.local (or /usr/local): the programs, the libraries they
    # load, and the desktop entry that registers Tori for .torrent files and magnet: links
    install(TARGETS Tori ToriCli ToriCore XenUI
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
    install(FILES Resource/io.github.jakerieger.Tori.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES Docs/icon.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
            RENAME io.github.jakerieger.Tori.png
    )
    install(FILES Resource/icon.ico DESTINATION ${CMAKE_INSTALL_DATADIR}/tori RENAME tori.ico)
endif ()

if (TORI_BUILD_TESTS)
    enable_testing()
    FetchContent_Declare(doctest
            GIT_REPOSITORY https://github.com/doctest/doctest.git
            GIT_TAG v2.4.11
            GIT_SHALLOW TRUE
            SOURCE_SUBDIR header-only-no-cmake
    )
    FetchContent_MakeAvailable(doctest)

    add_executable(ToriTests
            Tests/Main.cpp
            Tests/BencodeTests.cpp
            Tests/ChokerTests.cpp
            Tests/CreatorTests.cpp
            Tests/DhtTests.cpp
            Tests/EncodingTests.cpp
            Tests/EngineTests.cpp
            Tests/ExtensionTests.cpp
            Tests/FormatTests.cpp
            Tests/MagnetTests.cpp
            Tests/MetainfoTests.cpp
            Tests/PeerTests.cpp
            Tests/ResumeTests.cpp
            Tests/StorageTests.cpp
            Tests/TestUtil.hpp
            Tests/TrackerTests.cpp
    )
    target_include_directories(ToriTests SYSTEM PRIVATE "${doctest_SOURCE_DIR}")
    target_compile_options(ToriTests PRIVATE ${TORI_WARNINGS})
    # doctest's own std forward declarations can't stringify string_view on MSVC
    target_compile_definitions(ToriTests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
    target_link_libraries(ToriTests PRIVATE ToriCore)
    add_test(NAME ToriTests COMMAND ToriTests)
endif ()
