cmake_minimum_required(VERSION 3.25)
project(atrium_native VERSION 3.1.0 LANGUAGES CXX RC)
option(ATRIUM_DEVELOPMENT "Run without changing installed-app registration or Windows startup" ON)
option(ATRIUM_ASAN "Build with AddressSanitizer" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the core starts even if no runtime is installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo,Release>:Embedded>")
# Release keeps its symbols (a .pdb beside the .exe, not shipped), so a hang or a crash can be
# read; the optimisations are the same.
if(ATRIUM_ASAN)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/fsanitize=address>")
    add_link_options("$<$<CONFIG:Release>:/DEBUG;/INCREMENTAL:NO;/OPT:NOICF>")
else()
    add_link_options("$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")
endif()

add_subdirectory(core)

option(ATRIUM_BUILD_TESTS "Build native regression checks" OFF)
if(ATRIUM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# MSVC links its AddressSanitizer runtime as a DLL but leaves it in the compiler's
# own bin directory, so Atrium.exe and every test fail at start with 0xc0000135
# unless MSVC happens to be on PATH. Put it next to the binaries they run from.
if(ATRIUM_ASAN)
    set(_atrium_asan_name "clang_rt.asan_dynamic-x86_64.dll")
    get_filename_component(_atrium_msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(_atrium_asan_dll "${_atrium_msvc_bin}/${_atrium_asan_name}")
    if(EXISTS "${_atrium_asan_dll}")
        add_custom_target(asan_runtime ALL)
        set(_atrium_asan_dirs "${CMAKE_BINARY_DIR}")
        if(ATRIUM_BUILD_TESTS)
            list(APPEND _atrium_asan_dirs "${CMAKE_BINARY_DIR}/tests")
        endif()
        foreach(_atrium_asan_dir IN LISTS _atrium_asan_dirs)
            add_custom_command(TARGET asan_runtime POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "${_atrium_asan_dir}"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_atrium_asan_dll}" "${_atrium_asan_dir}/${_atrium_asan_name}"
                COMMENT "Copying the AddressSanitizer runtime into ${_atrium_asan_dir}")
        endforeach()
    else()
        message(WARNING "ATRIUM_ASAN is on but ${_atrium_asan_dll} is missing: install the 'C++ AddressSanitizer' component")
    endif()
endif()
