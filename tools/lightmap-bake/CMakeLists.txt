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
    set(PROTOC_EXECUTABLE "${DEFOLD_SDK_ROOT}/ext/bin/${DEFOLD_HOST_PAIR}/protoc.exe")
    set(PROTOBUF_LIBRARY "${DEFOLD_SDK_ROOT}/ext/lib/${DEFOLD_HOST_PAIR}/libprotobuf.lib")
else()
    set(PROTOC_EXECUTABLE "${DEFOLD_SDK_ROOT}/ext/bin/${DEFOLD_HOST_PAIR}/protoc")
    set(PROTOBUF_LIBRARY "${DEFOLD_SDK_ROOT}/ext/lib/${DEFOLD_HOST_PAIR}/libprotobuf.a")
endif()
if(NOT EXISTS "${PROTOC_EXECUTABLE}" OR NOT EXISTS "${PROTOBUF_LIBRARY}")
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
    COMMAND "${PROTOC_EXECUTABLE}"
        "--proto_path=${LIGHTBAKER_SCHEMA_DIR}"
        "--proto_path=${DEFOLD_PROTO_DIR}"
        "--proto_path=${DEFOLD_SDK_ROOT}/ext/include"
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
target_include_directories(lightbaker_proto SYSTEM PUBLIC
    "${DEFOLD_SDK_ROOT}/ext/include"
)

set(FETCHCONTENT_QUIET OFF)
set(TINYGLTF_BUILD_LOADER_EXAMPLE OFF CACHE BOOL "" FORCE)
set(TINYGLTF_HEADER_ONLY ON CACHE BOOL "" FORCE)
set(TINYGLTF_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    tinygltf
    URL https://github.com/syoyo/tinygltf/archive/refs/tags/v2.9.6.tar.gz
    URL_HASH SHA256=93e4dc0d2db81dcb8624379796244088e77c26252c73f2e50e4ff6e665af2f11
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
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

FetchContent_MakeAvailable(tinygltf xatlas embree)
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
    TINYGLTF_NOEXCEPTION
)
target_include_directories(lightmap-bake SYSTEM PRIVATE
    "${tinygltf_SOURCE_DIR}"
)
target_link_libraries(lightmap-bake PRIVATE
    embree
    lightbaker_xatlas
    lightbaker_proto
    "${PROTOBUF_LIBRARY}"
)
# Recent Defold SDKs ship protobuf with separate Abseil and UTF-8 archives.
# Compile the generated messages with the SDK's RTTI policy in that case.
set(DEFOLD_EXT_LIB "${DEFOLD_SDK_ROOT}/ext/lib/${DEFOLD_HOST_PAIR}")
file(GLOB PROTOBUF_SUPPORT
    "${DEFOLD_EXT_LIB}/*absl_*${CMAKE_STATIC_LIBRARY_SUFFIX}"
    "${DEFOLD_EXT_LIB}/*utf8_*${CMAKE_STATIC_LIBRARY_SUFFIX}")
if(PROTOBUF_SUPPORT)
    target_link_libraries(lightmap-bake PRIVATE ${PROTOBUF_SUPPORT})
    if(APPLE)
        target_link_libraries(lightmap-bake PRIVATE "-framework CoreFoundation" "-framework Foundation")
    endif()
    if(MSVC)
        target_compile_options(lightbaker_proto PRIVATE /GR-)
        set_source_files_properties(src/proto_scene.cpp src/transfer_rig.cpp PROPERTIES COMPILE_OPTIONS /GR-)
    else()
        target_compile_options(lightbaker_proto PRIVATE -fno-rtti)
        set_source_files_properties(src/proto_scene.cpp src/transfer_rig.cpp PROPERTIES COMPILE_OPTIONS -fno-rtti)
    endif()
endif()

find_library(DEFOLD_DLIB NAMES dlib_noasan dlib libdlib_noasan libdlib
    PATHS "${DEFOLD_SDK_ROOT}/lib/${DEFOLD_HOST_PAIR}" NO_DEFAULT_PATH)
if(DEFOLD_DLIB AND EXISTS "${DEFOLD_SDK_ROOT}/sdk/include/dmsdk/dlib/array.h")
    find_library(DEFOLD_PROFILE_NULL NAMES profile_null_noasan profile_null libprofile_null_noasan libprofile_null
        PATHS "${DEFOLD_SDK_ROOT}/lib/${DEFOLD_HOST_PAIR}" NO_DEFAULT_PATH)
    target_include_directories(lightmap-bake SYSTEM PRIVATE "${DEFOLD_SDK_ROOT}/sdk/include")
    target_compile_definitions(lightmap-bake PRIVATE LIGHTBAKER_HAS_DLIB=1)
    target_link_libraries(lightmap-bake PRIVATE "${DEFOLD_DLIB}")
    if(DEFOLD_PROFILE_NULL)
        target_link_libraries(lightmap-bake PRIVATE "${DEFOLD_PROFILE_NULL}")
    endif()
elseif(LIGHTBAKER_SURFACE_TRANSFER)
    message(FATAL_ERROR "Surface transfer requires the host Defold SDK headers and dlib. Disable with -DLIGHTBAKER_SURFACE_TRANSFER=OFF")
else()
    message(STATUS "Building a single-threaded host baker without dlib")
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
        set_target_properties(lightmap-bake PROPERTIES
            BUILD_RPATH "${oidn_SOURCE_DIR}/lib"
            INSTALL_RPATH "$ORIGIN"
        )
    endif()
endif()

if(MSVC)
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
install(FILES "${tinygltf_SOURCE_DIR}/LICENSE"
    COMPONENT lightbaker_tool
    DESTINATION licenses
    RENAME tinygltf-LICENSE.txt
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
