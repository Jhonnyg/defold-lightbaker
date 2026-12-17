cmake_minimum_required(VERSION 3.16)
project(lightbaker_embree LANGUAGES CXX)

include(FetchContent)
# The baker only needs CPU triangle intersection. Disable every unrelated
# Embree geometry/backend and use its internal task scheduler so the packaged
# host tool has no TBB runtime dependency.
set(EMBREE_STATIC_LIB ON CACHE BOOL "" FORCE)
# AppleClang can link only one instruction set with static Embree.
if(APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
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

FetchContent_MakeAvailable(embree)
# Standalone CI builds cache the static libraries, headers and license together.
install(FILES "${embree_SOURCE_DIR}/LICENSE.txt" DESTINATION . COMPONENT devel)
