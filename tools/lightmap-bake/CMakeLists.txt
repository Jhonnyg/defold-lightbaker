cmake_minimum_required(VERSION 3.16)

project(lightmap_bake VERSION 0.1.0 LANGUAGES CXX)

add_executable(lightmap-bake
    src/main.cpp
)

target_compile_features(lightmap-bake PRIVATE cxx_std_11)
target_compile_definitions(lightmap-bake PRIVATE
    LIGHTMAP_BAKE_VERSION="${PROJECT_VERSION}"
)

if(MSVC)
    target_compile_options(lightmap-bake PRIVATE /W4 /WX)
else()
    target_compile_options(lightmap-bake PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

install(TARGETS lightmap-bake
    RUNTIME DESTINATION .
)
