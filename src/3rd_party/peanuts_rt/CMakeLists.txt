# nxemu-companion: the second-screen companion runtime of Peanuts Native (Eden Duo's DSMod runtime,
# the .dsmod.zip package format) as a shared library that exports only its C API (peanuts_rt.h).
#
# It is a library of its own because the runtime brings its own Common::, Core:: and Settings:: stand-ins:
# linked into nxemu-os they would collide with the real ones. nxemu-os loads it only when a game has a
# companion to show (src/nxemu-os/companion).
#
# upstream/ is Peanuts Native's code as sync.py copies it, never edited; compat/msvc fills in what MSVC lacks.
cmake_minimum_required(VERSION 3.18)

set(PNRT_UPSTREAM ${CMAKE_CURRENT_SOURCE_DIR}/upstream)
set(PNRT_RT ${PNRT_UPSTREAM}/peanuts/rt)
set(PNRT_THIRD_PARTY ${PNRT_UPSTREAM}/peanuts/third_party)

file(GLOB PNRT_SOURCES CONFIGURE_DEPENDS
    ${PNRT_UPSTREAM}/include/core/mods/*.cpp
    ${PNRT_RT}/*.cpp
    ${PNRT_RT}/shim/*.cpp
)
list(APPEND PNRT_SOURCES
    ${PNRT_THIRD_PARTY}/bc_decoder/bc_decoder.cpp
    ${PNRT_THIRD_PARTY}/astc/video_core/textures/astc.cpp
)

add_library(nxemu-companion SHARED ${PNRT_SOURCES})
set_target_properties(nxemu-companion PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(nxemu-companion PRIVATE
    ${PNRT_RT}
    ${PNRT_RT}/shim
    ${PNRT_UPSTREAM}/include
    ${PNRT_THIRD_PARTY}
    ${PNRT_THIRD_PARTY}/stb
    ${PNRT_THIRD_PARTY}/bc_decoder
    ${PNRT_THIRD_PARTY}/astc
)
target_compile_definitions(nxemu-companion PRIVATE PNRT=1 EDEN_DSMOD_BUILD_DEV_TOOLS=0)

# zlib: engine_mercury.cpp inflates Metroid Dread's textures
if(TARGET zlibstatic)
    target_link_libraries(nxemu-companion PRIVATE zlibstatic)
    # The real zlib.h first: the runtime's shim/zlib.h only wraps the system one with #include_next
    get_target_property(_pnrt_zlib_includes zlibstatic INTERFACE_INCLUDE_DIRECTORIES)
    target_include_directories(nxemu-companion BEFORE PRIVATE ${_pnrt_zlib_includes})
else()
    find_package(ZLIB REQUIRED)
    target_link_libraries(nxemu-companion PRIVATE ZLIB::ZLIB)
endif()

find_package(Threads REQUIRED)
target_link_libraries(nxemu-companion PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

if(MSVC)
    target_sources(nxemu-companion PRIVATE
        compat/msvc/nxemu_pnrt_compat.cpp
        exports/peanuts_rt.def
    )
    target_include_directories(nxemu-companion BEFORE PRIVATE compat/msvc)
    target_compile_options(nxemu-companion PRIVATE
        /FI${CMAKE_CURRENT_SOURCE_DIR}/compat/msvc/nxemu_pnrt_compat.h
        /utf-8 /bigobj /permissive- /Zc:__cplusplus /W1
    )
    target_compile_definitions(nxemu-companion PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
elseif(APPLE)
    target_link_options(nxemu-companion PRIVATE
        "LINKER:-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/exports/peanuts_rt.exp"
        # The host functions the runtime declares weak stay unresolved: it checks them before a call
        "LINKER:-U,_vka_rb_available" "LINKER:-U,_vka_rb_submit" "LINKER:-U,_pn_host_power"
        "LINKER:-U,_pn_host_perf_totals" "LINKER:-U,_pn_host_aoc_open"
    )
else()
    target_compile_options(nxemu-companion PRIVATE -w)
    target_link_options(nxemu-companion PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports/peanuts_rt.map")
    if(ANDROID)
        target_link_libraries(nxemu-companion PRIVATE log)
        # The NDK's libc++ keeps std::jthread experimental (the runtime's redraw worker)
        target_compile_options(nxemu-companion PRIVATE -fexperimental-library)
        target_link_options(nxemu-companion PRIVATE -fexperimental-library)
    endif()
endif()

# Beside the executable, where nxemu-os looks for it
if(COMMAND nxemu_set_app_output)
    nxemu_set_app_output(nxemu-companion)
endif()
