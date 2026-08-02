cmake_minimum_required(VERSION 3.16)

project(lightmap_bake VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)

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

FetchContent_MakeAvailable(tinygltf xatlas embree)

add_library(lightbaker_xatlas STATIC
    "${xatlas_SOURCE_DIR}/source/xatlas/xatlas.cpp"
)
target_include_directories(lightbaker_xatlas PUBLIC
    "${xatlas_SOURCE_DIR}/source/xatlas"
)

add_executable(lightmap-bake
    src/baker.cpp
    src/gltf_scene.cpp
    src/main.cpp
    src/proto_scene.cpp
    src/uv_atlas.cpp
)

target_compile_features(lightmap-bake PRIVATE cxx_std_17)
target_compile_definitions(lightmap-bake PRIVATE
    LIGHTMAP_BAKE_VERSION="${PROJECT_VERSION}"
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
