cmake_minimum_required(VERSION 3.5)
project (faust)

#######################################
# versions management
set (VERSION 2.98.5)
macro (get_major_minor_patch version)
    string( REGEX REPLACE "([0-9]*)\\.([0-9]*)\\.([0-9]*)" "\\1"  VERSION_MAJOR ${version} )
    string( REGEX REPLACE "([0-9]*)\\.([0-9]*)\\.([0-9]*)" "\\2"  VERSION_MINOR ${version} )
    string( REGEX REPLACE "([0-9]*)\\.([0-9]*)\\.([0-9]*)" "\\3"  VERSION_PATCH ${version} )
endmacro()
get_major_minor_patch( ${VERSION} )
set (SOVERS ${VERSION_MAJOR})
message (STATUS "Configuring version ${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")

if (NOT DEFINED LIBSDIR)
    set ( LIBSDIR  lib)
endif()

get_filename_component(ROOT ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)
set (SRCDIR ${ROOT}/compiler)
set (BINDIR ${CMAKE_CURRENT_SOURCE_DIR}/bin)
set (LIBDIR ${CMAKE_CURRENT_SOURCE_DIR}/${LIBSDIR})

set (CMAKE_CXX_STANDARD 17)

#######################################
# Output options
option ( UNIVERSAL           "Compiles and combines x86_64 and arm64 architectures [MacOS]" off )
option ( IOS                 "Compiles for iOS" off )
option ( USE_LLVM_CONFIG     "Force use off llvm-config" on )
option ( INCLUDE_EXECUTABLE  "Include runtime executable" on )
option ( INCLUDE_STATIC      "Include static library" off )
option ( INCLUDE_DYNAMIC     "Include dynamic library" off )
option ( INCLUDE_OSC         "Include Faust OSC library" on )
option ( INCLUDE_HTTP        "Include Faust HTTPD library" on )
option ( INCLUDE_ITP         "Include Faust Machine library" off )
option ( INCLUDE_EMCC        "Include emcc targets" on )
option ( INCLUDE_WASM_GLUE   "Include wasm glue targets" on )
option ( MSVC_STATIC         "Use static runtimes with MSVC" off)
option ( NONDETERMINISM_LINT "Add compiler warning for nondeterminism" off)
option ( INCLUDE_WASMTIME    "Compile with wasmtime support" off)
option ( SELF_CONTAINED_LIBRARY    "Don't search system architecture files." off)
option ( LINK_LLVM_STATIC          "Link LLVM statically" on )
option ( INCLUDE_LLVM_STATIC_IN_ARCHIVE "Combine static LLVM .a files and libfaust.a in a single .a file" on )

if (INCLUDE_WASMTIME)
    # WASMTIME_LIB / WASMTIME_INCLUDE_DIR let an embedder point at a prebuilt
    # wasmtime C API (the official release artifacts) instead of a system-wide
    # install. Unset, the historical /usr/local layout is used.
    if (NOT WASMTIME_LIB)
        set(WASMTIME_LIB /usr/local/lib/libwasmtime.a)
    endif()
    get_filename_component(WASMTIME_LIB_DIR ${WASMTIME_LIB} DIRECTORY)
    link_directories(${WASMTIME_LIB_DIR})
    if (WASMTIME_INCLUDE_DIR)
        include_directories(${WASMTIME_INCLUDE_DIR})
    endif()
    add_compile_definitions(WASMTIME)
endif()


#######################################
# Check output options
if (UNIVERSAL AND NOT APPLE)
    message(WARNING "UNIVERSAL option is only available on MacOS or iOS")
endif()

####################################
# source and headers files
file (GLOB SRC ${SRCDIR}/*.cpp ${SRCDIR}/*/*.cpp ${SRCDIR}/draw/*/*.cpp)
include (misc/interval_flags.cmake)
file (GLOB HH  ${SRCDIR}/*.hh  ${SRCDIR}/*/*.hh)

####################################
# include directories
set (FAUST_INC ${SRCDIR}
    ${SRCDIR}/boxes ${SRCDIR}/documentator ${SRCDIR}/draw
    ${SRCDIR}/errors ${SRCDIR}/evaluate ${SRCDIR}/extended
    ${SRCDIR}/FaustAlgebra
    ${SRCDIR}/DirectedGraph
    ${SRCDIR}/interval
    ${SRCDIR}/generator
    ${SRCDIR}/generator/c
    ${SRCDIR}/generator/cpp
    ${SRCDIR}/generator/dlang
    ${SRCDIR}/generator/csharp
    ${SRCDIR}/generator/fir
    ${SRCDIR}/generator/julia
    ${SRCDIR}/generator/interpreter
    ${SRCDIR}/generator/rust
    ${SRCDIR}/generator/cmajor
    ${SRCDIR}/generator/vhdl
    ${SRCDIR}/normalize ${SRCDIR}/parallelize ${SRCDIR}/parser
    ${SRCDIR}/patternmatcher ${SRCDIR}/propagate ${SRCDIR}/signals
    ${SRCDIR}/tlib ${SRCDIR}/transform ${SRCDIR}/utils
    ${SRCDIR}/draw/device ${SRCDIR}/draw/schema
    ${SRCDIR}/../architecture /usr/local/include)

####################################
# LLVM
include (misc/llvm.cmake)
if (INCLUDE_LLVM)

    if ((NOT DEFINED LLVM_LIBS AND NOT MSVC)
        OR NOT DEFINED LLVM_LIB_DIR
        OR NOT DEFINED LLVM_INCLUDE_DIRS
        OR (DEFINED LLVM_INCLUDE_DIRS AND LLVM_INCLUDE_DIRS MATCHES "^$")
        OR NOT DEFINED LLVM_PACKAGE_VERSION
        OR (NOT DEFINED LLVM_DEFINITIONS AND NOT MSVC))

    if(USE_LLVM_CONFIG)
        llvm_config()
    else()
        llvm_cmake()
    endif()

    endif()
    llvm_check()

    string (REGEX REPLACE "([0-9]+)\\.[0-9]+.*" "\\1" LLVM_MAJOR_VERSION ${LLVM_PACKAGE_VERSION})
    string (REGEX REPLACE "[0-9]+\\.([0-9]+).*" "\\1" LLVM_MINOR_VERSION ${LLVM_PACKAGE_VERSION})
    if(LLVM_MAJOR_VERSION GREATER 9)
        set(LLVM_VERSION "LLVM_${LLVM_MAJOR_VERSION}0")
    else()
        set(LLVM_VERSION "LLVM_${LLVM_MAJOR_VERSION}${LLVM_MINOR_VERSION}")
    endif()

    # note that LLVM_LIB_DIR is not a definition that comes with find_package(LLVM)
    if (NOT DEFINED LLVM_LIB_DIR)
        set(LLVM_LIB_DIR "${LLVM_INCLUDE_DIRS}/../lib")
        message(STATUS "LLVM_LIB_DIR set to: ${LLVM_LIB_DIR}")
    endif()

    message(STATUS "LLVM_VERSION: ${LLVM_VERSION}")
    message(STATUS "LLVM_LIBS: ${LLVM_LIBS}")
    message(STATUS "LLVM_SYS_LIBS: ${LLVM_SYS_LIBS}")
    message(STATUS "LLVM_LIB_DIR: ${LLVM_LIB_DIR}")
    message(STATUS "LLVM_INCLUDE_DIRS: ${LLVM_INCLUDE_DIRS}")
    message(STATUS "LLVM_DEFINITIONS: ${LLVM_DEFINITIONS}")
    message(STATUS "LINK_LLVM_STATIC: ${LINK_LLVM_STATIC}")

    # the declarations below are redundant but necessary to cope with different cmake behaviors on different platforms
    set (TMP ${SRCDIR}/generator/llvm)
    if (NOT MSVC)
        # LLVM is often built without RTTI: a class that derives from one of its classes must
        # then be compiled without RTTI too. Only llvm_object_cache.cpp is. Never extend
        # -fno-rtti to a file that throws or catches an exception: on macOS arm64, the clients
        # of libfaust could no longer catch as std::exception what it throws (see
        # llvm_object_cache.cpp).
        foreach (PROP COMPILE_FLAGS CMAKE_CXX_FLAGS)
            set_property(SOURCE ${TMP}/llvm_object_cache.cpp APPEND_STRING PROPERTY ${PROP} "-fno-rtti ${LLVM_DEFINITIONS}")
            set_property(SOURCE ${TMP}/llvm_dsp_aux.cpp ${TMP}/llvm_dynamic_dsp_aux.cpp APPEND_STRING PROPERTY ${PROP} "${LLVM_DEFINITIONS}")
        endforeach()
    endif()

    set (FAUST_LIBS ${FAUST_LIBS} ${LLVM_LD_FLAGS} ${LLVM_LIBS})
    
    set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DLLVM_VERSION="${LLVM_PACKAGE_VERSION}" -DLLVM_BUILD_UNIVERSAL)

    if("${LLVM_PACKAGE_VERSION}" VERSION_GREATER_EQUAL 10)
        set (CMAKE_CXX_STANDARD 17)
    endif()
endif()

####################################
# platform dependent settings
if (WIN32 AND MSVC_STATIC)
    include (misc/msvc_static_runtime.cmake)
endif()
if(APPLE)
    if(IOS)
        set (CMAKE_XCODE_EFFECTIVE_PLATFORMS "iphoneos")
        set (CMAKE_OSX_ARCHITECTURES "arm64 armv7 armv7s")
        set (CMAKE_OSX_SYSROOT "iphoneos")
        set (CMAKE_XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET 8.0)
    else()
        set (MACSDK /Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk)
        if (EXISTS ${MACSDK})
            set (CMAKE_OSX_SYSROOT ${MACSDK})
        else()
            message ("WARNING No SDK at ${MACSDK}")
        endif()
        if (UNIVERSAL)
            message (STATUS "Compiles an universal binary")
            set (CMAKE_OSX_ARCHITECTURES x86_64 arm64)
            set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DLLVM_BUILD_UNIVERSAL)
        endif()
        # Conditionally add library directories
        if(EXISTS /opt/local/lib)
            message(STATUS "Found MacPorts: adding /opt/local/lib")
            link_directories(/opt/local/lib)
        endif()
        if(EXISTS /opt/homebrew/lib)
            message(STATUS "Found Homebrew: adding /opt/homebrew/lib")
            link_directories(/opt/homebrew/lib)
        endif()
    endif()
elseif(WIN32 OR MSYS)
    if (NOT MSVC)
        set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DWIN32 -D__MINGW32__)
    endif()
    set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -D_CRT_SECURE_NO_WARNINGS -D_USE_MATH_DEFINES)
    set (FAUST_LIBS ${FAUST_LIBS} Ws2_32) #.lib)
elseif(NOT ANDROID)
    set (FAUST_LIBS -lpthread ${FAUST_LIBS})
endif()

####################################
# compiler dependent settings

if (NONDETERMINISM_LINT)
    # A clang plugin is loaded by the clang that compiles faust, so it must be
    # built against that clang's own LLVM and Clang packages: look for them
    # under the compiler's prefix (e.g. /opt/local/libexec/llvm-23 for MacPorts,
    # /usr/lib/llvm-19 on Debian), which find_package does not search by default.
    if (NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        message (FATAL_ERROR "NONDETERMINISM_LINT needs an LLVM clang++ (got ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER})")
    endif()
    get_filename_component (LINT_CLANG_BINDIR ${CMAKE_CXX_COMPILER} DIRECTORY)
    get_filename_component (LINT_CLANG_PREFIX ${LINT_CLANG_BINDIR} DIRECTORY)
    list (APPEND CMAKE_PREFIX_PATH ${LINT_CLANG_PREFIX})
    add_subdirectory(../node-matcher-plugin node-matcher-plugin)
    # Only the targets built from the compiler sources are linted (they depend
    # on NodeMatcherPlugin below); the path is absolute because each target
    # compiles from its own build directory.
    set (NONDETERMINISM_LINT_FLAGS
        "-fplugin=$<TARGET_FILE:NodeMatcherPlugin>"
        "-fplugin-arg-NodeMatcherPlugin-${CMAKE_CURRENT_SOURCE_DIR}/lint.query")
endif()

if (MSVC)
    set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DMSVisualStudio)
else()
    set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DLIBDIR="${LIBSDIR}")
endif()

# tlib is a standalone library (see compiler/tlib); its TLIB_API visibility
# macro is mapped onto faust's LIBFAUST_API so the tlib symbols that belong to
# the public libfaust API (isNil, tree2str, CTree...) keep being exported.
set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DTLIB_EXPORT_HEADER=<faust/export.h> -DTLIB_API=LIBFAUST_API)

# Export the public signal API when building libfaust with hidden visibility.
set (FAUST_DEFINITIONS ${FAUST_DEFINITIONS} -DSIGS_EXPORT_HEADER=<faust/export.h> -DSIGS_API=LIBFAUST_API)

if (MSVC)
else()
    #set(CMAKE_CXX_FLAGS_DEBUG "-g -fsanitize=address -fno-omit-frame-pointer -fsanitize-address-use-after-scope -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-overloaded-virtual -Wshadow")
    set(CMAKE_CXX_FLAGS_DEBUG "-g -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-overloaded-virtual -Wshadow")
    set(CMAKE_CXX_FLAGS_RELEASE "-O3 -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-overloaded-virtual")
endif()

####################################
# Add the different targets
####################################
# The source commit, refreshed at every build (see build/gitversion.cmake).
# A version number names a release, not a build : two binaries from different
# commits print the same one, which leaves a test report unable to say what it
# judged.
set (GITVERSION_HEADER ${CMAKE_CURRENT_BINARY_DIR}/faustgitversion.h)
add_custom_target (gitversion ALL
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/.. -DOUT=${GITVERSION_HEADER}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/gitversion.cmake
    BYPRODUCTS ${GITVERSION_HEADER}
    COMMENT "Capturing the source commit")

if (INCLUDE_EXECUTABLE)
    add_executable(faust ${SRC} ${HH})
    if (NONDETERMINISM_LINT)
        add_dependencies(faust NodeMatcherPlugin)
        target_compile_options(faust PRIVATE ${NONDETERMINISM_LINT_FLAGS})
    endif()
    add_dependencies(faust gitversion)
    target_include_directories (faust PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    target_compile_definitions (faust PRIVATE ${FAUST_DEFINITIONS})
    if (INCLUDE_LLVM)
        target_link_directories(faust PRIVATE "${LLVM_LIB_DIR}")
    endif()
    target_include_directories (faust PRIVATE ${FAUST_INC} ${LLVM_INCLUDE_DIRS})
    target_link_libraries (faust PRIVATE ${FAUST_LIBS} ${WASMTIME_LIB})
    scan_backends (faust COMPILER)
    set_target_properties(faust PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${BINDIR})
    set_target_properties(faust PROPERTIES COMPILE_FLAGS -DFAUST_EXE)
    set (INSTALL_TARGETS faust)
endif()

# static faust library
if (INCLUDE_STATIC)
    add_library(staticlib STATIC ${SRC} ${HH})
    if (NONDETERMINISM_LINT)
        add_dependencies(staticlib NodeMatcherPlugin)
        target_compile_options(staticlib PRIVATE ${NONDETERMINISM_LINT_FLAGS})
    endif()
    target_compile_definitions (staticlib PRIVATE ${FAUST_DEFINITIONS})
    if (INCLUDE_LLVM)
        target_link_directories(staticlib PRIVATE "${LLVM_LIB_DIR}")
    endif()
    add_dependencies(staticlib gitversion)
    target_include_directories (staticlib PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    target_include_directories (staticlib PRIVATE ${FAUST_INC} ${LLVM_INCLUDE_DIRS})
    target_link_libraries (staticlib PRIVATE ${FAUST_LIBS} ${WASMTIME_LIB})
    set_target_properties(staticlib PROPERTIES 
        ARCHIVE_OUTPUT_DIRECTORY ${LIBDIR}
        LIBRARY_OUTPUT_DIRECTORY ${LIBDIR}
        ARCHIVE_OUTPUT_DIRECTORY_RELEASE ${LIBDIR}
        LIBRARY_OUTPUT_DIRECTORY_RELEASE ${LIBDIR})
    if (MSVC)
        set_target_properties(staticlib PROPERTIES OUTPUT_NAME libfaust)
    elseif (IOS)
        set_target_properties(staticlib PROPERTIES OUTPUT_NAME faust.ios)
    else()
        set_target_properties(staticlib PROPERTIES OUTPUT_NAME faust)
    endif()
    set_target_properties(staticlib PROPERTIES COMPILE_FLAGS "-DFAUST_LIB -DFAUST_STATIC_LIB"
        POSITION_INDEPENDENT_CODE ON)
    set (INSTALL_TARGETS ${INSTALL_TARGETS} staticlib)
    scan_backends (staticlib STATIC)
    if (INCLUDE_LLVM AND INCLUDE_LLVM_STATIC_IN_ARCHIVE)
        # The archive embeds the libraries of the LLVM found above: llvm-config
        # when it was used, else every LLVM library of LLVM_LIB_DIR.
        if (WIN32)
            set (MAKELIBCMD Make.llvm.static.bat "${LLVM_CONFIG_EXE}" "${LLVM_LIB_DIR}")
        else()
            set (MAKELIBCMD make -f Make.llvm.static "LLVM_CONFIG=${LLVM_CONFIG_EXE}" "LLVM_LIB_DIR=${LLVM_LIB_DIR}")
        endif()
        add_custom_command(TARGET staticlib POST_BUILD
                   COMMAND ${MAKELIBCMD}
                   WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                   COMMENT "Embed LLVM static libraries with libfaust" )
    endif()
endif()

# dynamic faust library
if (INCLUDE_DYNAMIC)
    add_library(dynamiclib SHARED ${SRC} ${HH})
    if (NONDETERMINISM_LINT)
        add_dependencies(dynamiclib NodeMatcherPlugin)
        target_compile_options(dynamiclib PRIVATE ${NONDETERMINISM_LINT_FLAGS})
    endif()
    target_compile_definitions (dynamiclib PRIVATE ${FAUST_DEFINITIONS})
    if (INCLUDE_LLVM)
        target_link_directories(dynamiclib PRIVATE "${LLVM_LIB_DIR}")
    endif()
    add_dependencies(dynamiclib gitversion)
    target_include_directories (dynamiclib PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    target_include_directories (dynamiclib PRIVATE ${FAUST_INC} ${LLVM_INCLUDE_DIRS})
    # set (FAUST_LIBS /usr/local/lib/libmir.a ${FAUST_LIBS})
    target_link_libraries (dynamiclib PRIVATE ${FAUST_LIBS} ${WASMTIME_LIB})
    # On ELF platforms the symbols of the static archives linked into
    # libfaust.so (a static LLVM, libwasmtime.a, static system libraries) would
    # otherwise be exported and interpose with another copy of the same
    # library loaded in the host process, e.g. Mesa's llvmpipe linking the
    # system libLLVM.so: the globals and static destructors of the two LLVMs
    # get mixed and the process aborts at exit (issue #1410). The public API
    # comes from libfaust's own objects (LIBFAUST_API), never from an archive,
    # so hiding every archive symbol is safe. Mach-O (two-level namespace) and
    # PE are not affected; wasm-ld has no such option.
    if (UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
        set_property(TARGET dynamiclib APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--exclude-libs,ALL")
    endif()
    if (WIN32 OR MSYS)
        enable_language(RC)
        set_target_properties(dynamiclib PROPERTIES
            ARCHIVE_OUTPUT_DIRECTORY ${LIBDIR}
            RUNTIME_OUTPUT_DIRECTORY ${LIBDIR})
        set_target_properties(dynamiclib PROPERTIES OUTPUT_NAME faust)
        target_sources (faust PRIVATE ${ROOT}/windows/faust.rc)
        target_sources (dynamiclib PRIVATE ${ROOT}/windows/faustdll.rc)
    else()
        if (IOS)
            set_target_properties(dynamiclib PROPERTIES OUTPUT_NAME faust.ios)
        else()
            set_target_properties(dynamiclib PROPERTIES OUTPUT_NAME faust)
        endif()
        set_target_properties(dynamiclib PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${LIBDIR})
        set_target_properties(dynamiclib PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY ${LIBDIR}
            VERSION ${VERSION}
            SOVERSION ${SOVERS})
    endif()
    set_target_properties(dynamiclib PROPERTIES COMPILE_FLAGS -DFAUST_LIB)
    scan_backends (dynamiclib DYNAMIC)
#    set (INSTALL_TARGETS ${INSTALL_TARGETS} dynamiclib)
endif()

# self contained library
if (SELF_CONTAINED_LIBRARY)
    add_definitions( -DFAUST_SELF_CONTAINED_LIB )
endif()

####################################
# add sub projects (emcc, osclib, interpreter)
####################################
if (${CMAKE_GENERATOR} STREQUAL Xcode OR ${CMAKE_CXX_COMPILER_ID} STREQUAL MSVC OR IOS)
    set (INCLUDE_EMCC off)
    set (INCLUDE_WASM_GLUE off)
endif()
if (INCLUDE_EMCC)
    add_subdirectory (emcc)
endif()
if (INCLUDE_WASM_GLUE)
    add_subdirectory (wasmglue)
endif()
if (INCLUDE_OSC OR OSCDYNAMIC)
    add_subdirectory (osc)
    set (SUBTARGETS ${SUBTARGETS} osc)
endif()
if (INCLUDE_HTTP OR HTTPDYNAMIC)
    add_subdirectory (http)
    set (SUBTARGETS ${SUBTARGETS} http)
endif()
if (INCLUDE_ITP OR ITPDYNAMIC)
    add_subdirectory (interp)
    set (SUBTARGETS ${SUBTARGETS} faustmachine)
endif()

####################################
# install section
####################################
set (ARCHDIR ${ROOT}/architecture)
set (ARCHINC ${ARCHDIR}/faust)
set (ARCHDIRS ${ARCHINC}/au ${ARCHINC}/audio ${ARCHINC}/dsp ${ARCHINC}/gui ${ARCHINC}/midi ${ARCHINC}/unity ${ARCHINC}/vst)

message (STATUS "Install location is ${CMAKE_INSTALL_PREFIX}")
message (STATUS "Install libraries in ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}")
message (STATUS "Include targets: ${INSTALL_TARGETS} ${SUBTARGETS}")

####################################
# install the faust compiler and libraries
if (PACK)
    set (CMAKE_INSTALL_PREFIX .)
endif()

install ( TARGETS ${INSTALL_TARGETS}
    RUNTIME DESTINATION ${CMAKE_INSTALL_PREFIX}/bin
    LIBRARY DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust
)

if (INCLUDE_DYNAMIC)
install ( TARGETS dynamiclib
    RUNTIME DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
)
endif()

####################################
# install the faust with llvm library
if (INCLUDE_LLVM AND INCLUDE_STATIC)
if (WIN32)
    set (LFWITHLLVM  ${LIBDIR}/libfaustwithllvm.lib)
else()
    set (LFWITHLLVM  ${LIBDIR}/libfaustwithllvm.a)
endif()
install (
    FILES  ${LFWITHLLVM} DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    OPTIONAL
)
endif()

####################################
# install headers
install (
    DIRECTORY ${ARCHDIRS} DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
    GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    PATTERN ".DS_Store" EXCLUDE
    PATTERN "*.o" EXCLUDE
)
install (
    FILES ${ARCHINC}/miniaudio.h ${ARCHINC}/misc.h ${ARCHINC}/sound-file.h ${ARCHINC}/export.h DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)
install (
    FILES ${SRCDIR}/generator/libfaust.h DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust/dsp
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)
# the file below is part of the httpd lib but installed even if the lib is not part of the config
# this is due to the fact that faust -i will try to read it (depending on the architecture file)
install (
    FILES ${ARCHDIR}/httpdlib/src/include/HTTPDControler.h DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust/gui
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)
# the same for the headers of the OSC lib, which faust -i reads through
# faust/gui/OSCUI.h (max-msp64.cpp, used by faust2w64max6, for instance)
install (
    FILES ${ARCHDIR}/osclib/faust/faust/OSCControler.h ${ARCHDIR}/osclib/faust/faust/OSCIO.h DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust/gui
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)
install (
    DIRECTORY ${ARCHDIR}/osclib/faust/faust/osc/ DESTINATION ${CMAKE_INSTALL_PREFIX}/include/faust/osc
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
    GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    FILES_MATCHING PATTERN "*.h"
)

####################################
# install faust2xxx tools
file (GLOB FAUST2XXX ${ROOT}/tools/faust2appls/faust2* ${ROOT}/tools/faust2appls/faustremote ${ROOT}/tools/faust2appls/encoderunitypackage ${ROOT}/tools/faust2appls/usage.sh ${ROOT}/tools/faust2appls/filename2ident ${ROOT}/tools/faust2sc-1.0.0/faust2sc )
install (
    FILES ${FAUST2XXX} DESTINATION ${CMAKE_INSTALL_PREFIX}/bin
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_EXECUTE WORLD_READ
)
# With LLVM embedded in libfaustwithllvm.a, Make.llvm.static writes a
# faust-config with the system libraries of that LLVM next to the binary.
if (INCLUDE_LLVM AND INCLUDE_STATIC AND INCLUDE_LLVM_STATIC_IN_ARCHIVE AND NOT WIN32)
    set (FAUST_CONFIG ${BINDIR}/faust-config)
else()
    set (FAUST_CONFIG ${ROOT}/tools/faust-config)
endif()
install (
    FILES  ${FAUST_CONFIG} ${ROOT}/tools/faust2appls/faustoptflags ${ROOT}/tools/faust2appls/faustpath DESTINATION ${CMAKE_INSTALL_PREFIX}/bin
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_EXECUTE WORLD_READ
)

####################################
# install sound2xxx tools
file (GLOB SOUND2XXX ${ROOT}/tools/sound2faust/sound2faust ${ROOT}/tools/sound2faust/sound2file ${ROOT}/tools/sound2faust/sound2reader)
install (
    FILES ${SOUND2XXX} DESTINATION ${CMAKE_INSTALL_PREFIX}/bin
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_EXECUTE WORLD_READ
    OPTIONAL
)

####################################
# install shared resources
install (
    FILES ${ROOT}/documentation/man/man1/faust.1 DESTINATION ${CMAKE_INSTALL_PREFIX}/share/man/man1
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)

install (
    FILES  ${ARCHDIR}/httpdlib/src/hexa/jsscripts DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust/js
    RENAME jsscripts.js
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)

install (
    FILES  ${ARCHDIR}/httpdlib/src/hexa/stylesheet DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust/js
    RENAME stylesheet.js
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)

####################################
# install examples
install (
    DIRECTORY     ${ROOT}/examples DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
        GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    PATTERN ".DS_Store" EXCLUDE
)

# install faust libraries
file (GLOB FAUSTDSPLIBS ${ROOT}/libraries/*.lib ${ROOT}/libraries/old/*.lib ${ROOT}/libraries/dx7/*.lib)
file (GLOB FAUSTDPSEMB ${ROOT}/libraries/embedded/*.lib)
# install various files from the architecture root folder
file (GLOB FAUSTARCHS ${ARCHDIR}/*.cpp ${ARCHDIR}/*.c ${ARCHDIR}/*.cs ${ARCHDIR}/*.rs ${ARCHDIR}/*.jl
                    ${ARCHDIR}/*.java ${ARCHDIR}/*.h 
                    ${ARCHDIR}/*.d ${ARCHDIR}/mathdoctexts-*.txt  
                    ${ARCHDIR}/latexheader.tex)
install (
    FILES ${FAUSTDSPLIBS} ${FAUSTARCHS} ${ROOT}/tools/faust2appls/Info.plist DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)
install (
    FILES ${FAUSTDPSEMB} DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust/embedded
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)

####################################
# install the CLAP headers next to the CLAP architecture
#
# faust2clap compiles a plugin against these. They are git submodules rather
# than repository content, so without this an installed Faust could not build
# a CLAP plugin at all and the tool required a source checkout.
#
# Both projects ship headers under include/clap/ and the two trees do not
# overlap, so they merge into one include root. Guarded on the submodules being
# checked out: a build from a shallow clone must not fail here.
if (EXISTS ${ROOT}/external/clap-sdk/include/clap/clap.h AND
    EXISTS ${ROOT}/external/clap-helpers/include/clap/helpers)
    install (
        DIRECTORY ${ROOT}/external/clap-sdk/include/clap
                  ${ROOT}/external/clap-helpers/include/clap
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust/clap/include
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
        DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
        GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    )
else()
    message (STATUS "CLAP submodules absent: faust2clap will need --clap-sdk")
endif()

# install folders
set (ARCHSRC android api AU audiokit chaos-stratus clap cmajor comparator daisy esp32 hothouse iOS jax juce julia max-msp nodejs osclib sam smartKeyboard svgplot teensy unity rust vcvrack webaudio wwise)
foreach (dir ${ARCHSRC})
    set(ARCHFOLDERS ${ARCHFOLDERS} ${ARCHDIR}/${dir})
endforeach()
set(ARCHFOLDERS ${ARCHFOLDERS} ${ARCHDIR}/httpdlib/html/js)

install (
    DIRECTORY ${ARCHFOLDERS} DESTINATION ${CMAKE_INSTALL_PREFIX}/share/faust
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
    GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    PATTERN ".DS_Store" EXCLUDE
    PATTERN "*.o" EXCLUDE
)

####################################
# install ios lib
if (NOT WIN32)
    install (
        FILES ${ARCHDIR}/ios-libsndfile.a DESTINATION ${CMAKE_INSTALL_PREFIX}/${LIBSDIR}
        PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    )
endif()

####################################
# install VS redistributables
if (MSVC)
  include (InstallRequiredSystemLibraries)
endif()

####################################
# cpack section
####################################
set (CPACK_PACKAGE_NAME   "Faust")
set (CPACK_PACKAGE_VENDOR "GRAME")
set (CPACK_DEBIAN_PACKAGE_MAINTAINER "nobody@localhost.internal")
set (CPACK_PACKAGE_DESCRIPTION_SUMMARY "FAUST - a functional programming language designed for real-time signal processing and synthesis.")
set (CPACK_PACKAGE_VERSION   ${VERSION})
set (CPACK_PACKAGE_VERSION_MAJOR   ${VERSION_MAJOR})
set (CPACK_PACKAGE_VERSION_MINOR   ${VERSION_MINOR})
set (CPACK_PACKAGE_VERSION_PATCH   ${VERSION_PATCH})

set (CPACK_MONOLITHIC_INSTALL true)
set (CPACK_RESOURCE_FILE_LICENSE  ${ROOT}/COPYING.txt)
set (CPACK_PACKAGE_INSTALL_DIRECTORY  Faust)

####################################
# NSIS specific section
set (CPACK_NSIS_INSTALL_ROOT "C:\\\\Program Files")
set (CPACK_NSIS_MODIFY_PATH on)
set (CPACK_NSIS_MUI_ICON "${ROOT}/build/package/faust.ico")

include (CPack)
