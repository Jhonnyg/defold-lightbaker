cmake_minimum_required(VERSION 3.16)

project(lightmap_bake VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)

option(LIGHTBAKER_SURFACE_TRANSFER "Build the native DRP surface transfer baker" ON)
set(DEFOLD_SDK_ROOT "$ENV{DYNAMO_HOME}" CACHE PATH "Defold SDK used for protobuf")
if(NOT DEFOLD_SDK_ROOT)
    message(FATAL_ERROR "DEFOLD_SDK_ROOT or DYNAMO_HOME is required")
endif()

if(APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    set(DEFOLD_HOST_PAIR arm64-macos)
elseif(APPLE)
    set(DEFOLD_HOST_PAIR x86_64-macos)
elseif(WIN32)
    set(DEFOLD_HOST_PAIR x86_64-win32)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(DEFOLD_HOST_PAIR arm64-linux)
else()
    set(DEFOLD_HOST_PAIR x86_64-linux)
endif()

if(WIN32)
    set(BAKER_PROTOC "${DEFOLD_SDK_ROOT}/ext/bin/${DEFOLD_HOST_PAIR}/protoc.exe")
    set(BAKER_PROTOBUF "${DEFOLD_SDK_ROOT}/ext/lib/${DEFOLD_HOST_PAIR}/libprotobuf.lib")
else()
    set(BAKER_PROTOC "${DEFOLD_SDK_ROOT}/ext/bin/${DEFOLD_HOST_PAIR}/protoc")
    set(BAKER_PROTOBUF "${DEFOLD_SDK_ROOT}/ext/lib/${DEFOLD_HOST_PAIR}/libprotobuf.a")
endif()
set(BAKER_PROTO_INCLUDE "${DEFOLD_SDK_ROOT}/ext/include")
if(NOT EXISTS "${BAKER_PROTOBUF}")
    # Public SDKs contain the protoc used for Bob's Java bindings but omit
    # the C++ runtime. Generate C++ with the compiler from the same package
    # as the static library. Never mix the two protobuf versions.
    set(Protobuf_USE_STATIC_LIBS ON)
    find_package(Protobuf 3.21 REQUIRED MODULE)
    if(NOT Protobuf_PROTOC_EXECUTABLE OR NOT Protobuf_LIBRARY MATCHES "[.](a|lib)$")
        message(FATAL_ERROR "The native baker needs matching protoc and static protobuf libraries")
    endif()
    set(BAKER_PROTOC "${Protobuf_PROTOC_EXECUTABLE}")
    set(BAKER_PROTOBUF protobuf::libprotobuf)
    set(BAKER_PROTO_INCLUDE "${Protobuf_INCLUDE_DIR}")
elseif(NOT EXISTS "${BAKER_PROTOC}")
    message(FATAL_ERROR "Defold protobuf tools are missing for ${DEFOLD_HOST_PAIR}")
endif()

set(PROTO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated-proto")
set(LIGHTBAKER_SCHEMA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../lightbaker/commonsrc")
set(DEFOLD_PROTO_DIR "${DEFOLD_SDK_ROOT}/share/proto")
set(PROTO_SOURCES
    "${PROTO_GEN_DIR}/lightbaker_ddf.pb.cc"
    "${PROTO_GEN_DIR}/gamesys/data_ddf.pb.cc"
    "${PROTO_GEN_DIR}/ddf/ddf_struct.pb.cc"
    "${PROTO_GEN_DIR}/ddf/ddf_extensions.pb.cc"
)
add_custom_command(
    OUTPUT ${PROTO_SOURCES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PROTO_GEN_DIR}"
    COMMAND "${BAKER_PROTOC}"
        "--proto_path=${LIGHTBAKER_SCHEMA_DIR}"
        "--proto_path=${DEFOLD_PROTO_DIR}"
        "--proto_path=${BAKER_PROTO_INCLUDE}"
        "--cpp_out=${PROTO_GEN_DIR}"
        lightbaker_ddf.proto gamesys/data_ddf.proto ddf/ddf_struct.proto ddf/ddf_extensions.proto
    DEPENDS
        "${LIGHTBAKER_SCHEMA_DIR}/lightbaker_ddf.proto"
        "${DEFOLD_PROTO_DIR}/gamesys/data_ddf.proto"
        "${DEFOLD_PROTO_DIR}/ddf/ddf_struct.proto"
        "${DEFOLD_PROTO_DIR}/ddf/ddf_extensions.proto"
    VERBATIM
)
add_library(lightbaker_proto STATIC ${PROTO_SOURCES})
target_compile_features(lightbaker_proto PRIVATE cxx_std_17)
target_include_directories(lightbaker_proto PUBLIC
    "${PROTO_GEN_DIR}"
)
target_include_directories(lightbaker_proto SYSTEM PUBLIC "${BAKER_PROTO_INCLUDE}")

set(FETCHCONTENT_QUIET OFF)
# Bob's model importer builds this header directly into modelc. The public
# SDK does not expose a compatible modelc C++ ABI. Use the same parser here
# so the standalone UV command works without starting a JVM.
set(DEFOLD_CGLTF_DIR "$ENV{DEFOLD_CGLTF_DIR}" CACHE PATH "Directory containing Defold's modelc cgltf.h")
if(NOT DEFOLD_CGLTF_DIR)
    set(DEFOLD_CGLTF_REV 7ba07cd0253d5551e622d34e187da1c71e5bd046)
    set(DEFOLD_CGLTF_SHA256 a3af768f7d1efa4548d2277a54c4bf26fb6ae8f721c5faaf852d7a2c81d3fea6)
    # A locally built SDK normally lives in <defold>/tmp/dynamo_home.
    set(MODELC_DIR "${DEFOLD_SDK_ROOT}/../../engine/modelc/src/cgltf")
    if(EXISTS "${MODELC_DIR}/cgltf.h")
        file(SHA256 "${MODELC_DIR}/cgltf.h" MODELC_SHA256)
    endif()
    if(MODELC_SHA256 STREQUAL DEFOLD_CGLTF_SHA256)
        set(DEFOLD_CGLTF_DIR "${MODELC_DIR}")
    else()
        set(DEFOLD_CGLTF_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/defold-cgltf")
        file(MAKE_DIRECTORY "${DEFOLD_CGLTF_DIR}")
        file(DOWNLOAD
            "https://raw.githubusercontent.com/defold/defold/${DEFOLD_CGLTF_REV}/engine/modelc/src/cgltf/cgltf.h"
            "${DEFOLD_CGLTF_DIR}/cgltf.h"
            EXPECTED_HASH SHA256=${DEFOLD_CGLTF_SHA256} TLS_VERIFY ON)
    endif()
endif()
file(READ "${DEFOLD_CGLTF_DIR}/cgltf.h" CGLTF_HEADER)
string(FIND "${CGLTF_HEADER}" "/* cgltf is distributed under MIT license:" NOTICE_START)
if(NOTICE_START LESS 0)
    message(FATAL_ERROR "Missing Defold cgltf license notice")
endif()
string(SUBSTRING "${CGLTF_HEADER}" ${NOTICE_START} -1 CGLTF_LICENSE)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cgltf-LICENSE.txt" "${CGLTF_LICENSE}")

FetchContent_Declare(
    xatlas
    URL https://github.com/jpcy/xatlas/archive/f700c7790aaa030e794b52ba7791a05c085faf0c.tar.gz
    URL_HASH SHA256=57b56dbedab3bf0a487e4c0ed3cc3fe79210d4a008d59a8326af59196a3487eb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# The baker only needs CPU triangle intersection. Disable every unrelated
# Embree geometry/backend and use its internal task scheduler so the packaged
# host tool has no TBB runtime dependency.
set(EMBREE_STATIC_LIB ON CACHE BOOL "" FORCE)
# AppleClang can link only one instruction set with static Embree.
if(DEFOLD_HOST_PAIR STREQUAL "x86_64-macos")
    set(EMBREE_MAX_ISA SSE2 CACHE STRING "" FORCE)
endif()
set(EMBREE_TUTORIALS OFF CACHE BOOL "" FORCE)
set(EMBREE_ISPC_SUPPORT OFF CACHE BOOL "" FORCE)
set(EMBREE_TASKING_SYSTEM INTERNAL CACHE STRING "" FORCE)
set(EMBREE_GEOMETRY_TRIANGLE ON CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_QUAD OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_CURVE OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_SUBDIVISION OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_USER OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_INSTANCE OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_INSTANCE_ARRAY OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_GRID OFF CACHE BOOL "" FORCE)
set(EMBREE_GEOMETRY_POINT OFF CACHE BOOL "" FORCE)
set(EMBREE_RAY_PACKETS OFF CACHE BOOL "" FORCE)
set(EMBREE_FILTER_FUNCTION OFF CACHE BOOL "" FORCE)
set(EMBREE_RAY_MASK OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    embree
    URL https://github.com/RenderKit/embree/archive/refs/tags/v4.4.1.tar.gz
    URL_HASH SHA256=dcf338cc61b636c871ccf370e673bfd380c5ecb71ce49ad50f28e1d4ec9995dc
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# OIDN's official release archives contain the trained RTLightmap weights and
# host runtime dependencies. Source archives require Git LFS plus ISPC/TBB at
# build time, so consume the pinned host package instead.
set(LIGHTBAKER_OIDN_VERSION 2.4.1)
set(LIGHTBAKER_OIDN_SUPPORTED TRUE)
if(APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    set(LIGHTBAKER_OIDN_ARCHIVE "oidn-${LIGHTBAKER_OIDN_VERSION}.arm64.macos.tar.gz")
    set(LIGHTBAKER_OIDN_SHA256 "f1d7370bc09242bbd72d405b424ba240fd4d64103f3e607cdfeeaa2f2718cfb8")
elseif(APPLE)
    set(LIGHTBAKER_OIDN_ARCHIVE "oidn-${LIGHTBAKER_OIDN_VERSION}.x86_64.macos.tar.gz")
    set(LIGHTBAKER_OIDN_SHA256 "b9addf2855ee36d7768fd02d4d540e64612096487bad302e608d04e639ae1584")
elseif(WIN32)
    set(LIGHTBAKER_OIDN_ARCHIVE "oidn-${LIGHTBAKER_OIDN_VERSION}.x64.windows.zip")
    set(LIGHTBAKER_OIDN_SHA256 "682d94ba57525ed177d73412e0ed903f576867bd048f830a5c6f63c56b25e8b8")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    set(LIGHTBAKER_OIDN_ARCHIVE "oidn-${LIGHTBAKER_OIDN_VERSION}.x86_64.linux.tar.gz")
    set(LIGHTBAKER_OIDN_SHA256 "b69ca2443a226ef692ca46bdc4f89995b1e99091f2665b906cbe07e9673e48cc")
else()
    set(LIGHTBAKER_OIDN_SUPPORTED FALSE)
    message(WARNING "OIDN ${LIGHTBAKER_OIDN_VERSION} has no official package for ${DEFOLD_HOST_PAIR}; using the bilateral fallback")
endif()
if(LIGHTBAKER_OIDN_SUPPORTED)
    FetchContent_Declare(
        oidn
        URL "https://github.com/RenderKit/oidn/releases/download/v${LIGHTBAKER_OIDN_VERSION}/${LIGHTBAKER_OIDN_ARCHIVE}"
        URL_HASH "SHA256=${LIGHTBAKER_OIDN_SHA256}"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
endif()

FetchContent_MakeAvailable(xatlas embree)
if(LIGHTBAKER_OIDN_SUPPORTED)
    FetchContent_MakeAvailable(oidn)
    find_package(OpenImageDenoise ${LIGHTBAKER_OIDN_VERSION} CONFIG REQUIRED
        PATHS "${oidn_SOURCE_DIR}/lib/cmake/OpenImageDenoise-${LIGHTBAKER_OIDN_VERSION}"
        NO_DEFAULT_PATH
    )
endif()

add_library(lightbaker_xatlas STATIC
    "${xatlas_SOURCE_DIR}/source/xatlas/xatlas.cpp"
)
target_include_directories(lightbaker_xatlas PUBLIC
    "${xatlas_SOURCE_DIR}/source/xatlas"
)

add_executable(lightmap-bake
    src/bake_jobs.cpp
    src/baker.cpp
    src/denoiser.cpp
    src/gltf_scene.cpp
    src/gltf_writer.cpp
    src/integrator.cpp
    src/probe_placement.cpp
    src/probe_filter.cpp
    src/probe_diagnostics.cpp
    src/probe_sh.cpp
    src/main.cpp
    src/proto_scene.cpp
    src/uv_atlas.cpp
)

target_compile_features(lightmap-bake PRIVATE cxx_std_17)
target_compile_definitions(lightmap-bake PRIVATE
    LIGHTMAP_BAKE_VERSION="${PROJECT_VERSION}"
    LIGHTBAKER_HAS_OIDN=$<BOOL:${LIGHTBAKER_OIDN_SUPPORTED}>
)
target_include_directories(lightmap-bake SYSTEM PRIVATE
    "${DEFOLD_CGLTF_DIR}"
    "${DEFOLD_SDK_ROOT}/ext/include"
)
target_link_libraries(lightmap-bake PRIVATE
    embree
    lightbaker_xatlas
    lightbaker_proto
    "${BAKER_PROTOBUF}"
)
# Recent Defold SDKs ship protobuf with separate Abseil and UTF-8 archives.
# Compile the generated messages with the SDK's RTTI policy in that case.
set(DEFOLD_EXT_LIB "${DEFOLD_SDK_ROOT}/ext/lib/${DEFOLD_HOST_PAIR}")
file(GLOB PROTOBUF_SUPPORT
    "${DEFOLD_EXT_LIB}/*absl_*${CMAKE_STATIC_LIBRARY_SUFFIX}"
    "${DEFOLD_EXT_LIB}/*utf8_*${CMAKE_STATIC_LIBRARY_SUFFIX}")
if(PROTOBUF_SUPPORT AND NOT BAKER_PROTOBUF STREQUAL "protobuf::libprotobuf")
    target_link_libraries(lightmap-bake PRIVATE ${PROTOBUF_SUPPORT})
    if(MSVC)
        target_compile_options(lightbaker_proto PRIVATE /GR-)
        set_source_files_properties(src/proto_scene.cpp src/transfer_rig.cpp src/gltf_writer.cpp PROPERTIES COMPILE_OPTIONS /GR-)
    else()
        target_compile_options(lightbaker_proto PRIVATE -fno-rtti)
        set_source_files_properties(src/proto_scene.cpp src/transfer_rig.cpp src/gltf_writer.cpp PROPERTIES COMPILE_OPTIONS -fno-rtti)
    endif()
endif()

find_library(DEFOLD_DLIB NAMES dlib_noasan dlib libdlib_noasan libdlib
    PATHS "${DEFOLD_SDK_ROOT}/lib/${DEFOLD_HOST_PAIR}" NO_DEFAULT_PATH)
if(DEFOLD_DLIB AND EXISTS "${DEFOLD_SDK_ROOT}/sdk/include/dmsdk/dlib/array.h")
    find_library(DEFOLD_PROFILE_NULL NAMES profile_null_noasan profile_null libprofile_null_noasan libprofile_null
        PATHS "${DEFOLD_SDK_ROOT}/lib/${DEFOLD_HOST_PAIR}" NO_DEFAULT_PATH)
    target_include_directories(lightmap-bake SYSTEM PRIVATE "${DEFOLD_SDK_ROOT}/sdk/include")
    target_link_libraries(lightmap-bake PRIVATE "${DEFOLD_DLIB}")
    # dmCrypt::Base64Encode uses Foundation on Apple and mbedTLS elsewhere.
    if(APPLE)
        target_link_libraries(lightmap-bake PRIVATE "-framework CoreFoundation" "-framework Foundation")
    else()
        find_library(DEFOLD_MBEDTLS NAMES dmbedtls_noasan dmbedtls libdmbedtls_noasan libdmbedtls
            PATHS "${DEFOLD_SDK_ROOT}/lib/${DEFOLD_HOST_PAIR}" NO_DEFAULT_PATH)
        if(DEFOLD_MBEDTLS)
            target_link_libraries(lightmap-bake PRIVATE "${DEFOLD_MBEDTLS}")
        endif()
    endif()
    if(DEFOLD_PROFILE_NULL)
        target_link_libraries(lightmap-bake PRIVATE "${DEFOLD_PROFILE_NULL}")
    endif()
else()
    message(FATAL_ERROR "The native baker requires the host Defold SDK headers and dlib.")
endif()

if(LIGHTBAKER_SURFACE_TRANSFER)
    find_package(ZLIB REQUIRED)
    target_sources(lightmap-bake PRIVATE src/transfer.cpp src/transfer_package.cpp src/transfer_lighting.cpp src/transfer_rig.cpp)
    target_compile_definitions(lightmap-bake PRIVATE LIGHTBAKER_SURFACE_TRANSFER=1)
    target_link_libraries(lightmap-bake PRIVATE ZLIB::ZLIB)
    if(NOT MSVC)
        set_source_files_properties(src/transfer.cpp src/transfer_package.cpp src/transfer_lighting.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
    endif()
endif()
if(LIGHTBAKER_OIDN_SUPPORTED)
    target_link_libraries(lightmap-bake PRIVATE OpenImageDenoise)
    if(APPLE)
        set_target_properties(lightmap-bake PROPERTIES
            BUILD_RPATH "${oidn_SOURCE_DIR}/lib"
            INSTALL_RPATH "@loader_path"
        )
    elseif(UNIX)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # OIDN loads its own core, CPU device and TBB from beside the tool.
            # DT_RUNPATH only covers direct dependencies. Use DT_RPATH so
            # the bundled libraries also inherit the executable's $ORIGIN.
            target_link_options(lightmap-bake PRIVATE "LINKER:--disable-new-dtags")
        endif()
        set_target_properties(lightmap-bake PROPERTIES
            BUILD_RPATH "${oidn_SOURCE_DIR}/lib"
            INSTALL_RPATH "$ORIGIN"
        )
    endif()
endif()

if(MSVC)
    target_compile_definitions(lightmap-bake PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    target_link_libraries(lightmap-bake PRIVATE ws2_32 iphlpapi bcrypt crypt32 shell32)
    target_compile_options(lightmap-bake PRIVATE /W4 /WX)
else()
    target_compile_options(lightmap-bake PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

install(TARGETS lightmap-bake
    COMPONENT lightbaker_tool
    RUNTIME DESTINATION .
)
install(FILES "${embree_SOURCE_DIR}/LICENSE.txt"
    COMPONENT lightbaker_tool
    DESTINATION licenses
    RENAME Embree-LICENSE.txt
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/cgltf-LICENSE.txt"
    COMPONENT lightbaker_tool
    DESTINATION licenses
)
install(FILES "${xatlas_SOURCE_DIR}/LICENSE"
    COMPONENT lightbaker_tool
    DESTINATION licenses
    RENAME xatlas-LICENSE.txt
)
if(LIGHTBAKER_OIDN_SUPPORTED)
    if(WIN32)
        install(DIRECTORY "${oidn_SOURCE_DIR}/bin/"
            COMPONENT lightbaker_tool
            DESTINATION .
            FILES_MATCHING
            PATTERN "OpenImageDenoise*.dll"
            PATTERN "tbb*.dll"
            PATTERN "*device_sycl*" EXCLUDE
            PATTERN "*device_cuda*" EXCLUDE
            PATTERN "*device_hip*" EXCLUDE
        )
    elseif(APPLE)
        install(FILES
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise.2.dylib"
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise.${LIGHTBAKER_OIDN_VERSION}.dylib"
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise_core.${LIGHTBAKER_OIDN_VERSION}.dylib"
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise_device_cpu.${LIGHTBAKER_OIDN_VERSION}.dylib"
            "${oidn_SOURCE_DIR}/lib/libtbb.12.dylib"
            "${oidn_SOURCE_DIR}/lib/libtbb.12.17.dylib"
            COMPONENT lightbaker_tool
            DESTINATION .
        )
    else()
        install(FILES
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise.so.2"
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise.so.${LIGHTBAKER_OIDN_VERSION}"
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise_core.so.${LIGHTBAKER_OIDN_VERSION}"
            "${oidn_SOURCE_DIR}/lib/libOpenImageDenoise_device_cpu.so.${LIGHTBAKER_OIDN_VERSION}"
            "${oidn_SOURCE_DIR}/lib/libtbb.so.12"
            "${oidn_SOURCE_DIR}/lib/libtbb.so.12.17"
            COMPONENT lightbaker_tool
            DESTINATION .
        )
    endif()
    install(FILES "${oidn_SOURCE_DIR}/doc/LICENSE.txt"
        COMPONENT lightbaker_tool
        DESTINATION licenses
        RENAME OIDN-LICENSE.txt
    )
    install(FILES "${oidn_SOURCE_DIR}/doc/third-party-programs.txt"
        COMPONENT lightbaker_tool
        DESTINATION licenses
        RENAME OIDN-third-party-programs.txt
    )
endif()
