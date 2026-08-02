cmake_minimum_required(VERSION 3.16)

project(lightmap_bake VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)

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
