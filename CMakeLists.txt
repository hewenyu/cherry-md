cmake_minimum_required(VERSION 3.20)
project(cherry_md LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CHERRY_MD_BUILD_TESTS "Build C++ and extension verification tests" ON)
option(CHERRY_MD_WERROR "Treat compiler warnings as errors" OFF)

add_library(cherry_md_core STATIC
    src/core/auth.cpp
    src/core/json.cpp
    src/core/sha256.cpp
    src/html/html_byline.cpp
    src/html/html_cherry_css_math.cpp
    src/html/html_cherry_dom_blocks.cpp
    src/html/html_cherry_dom_extract.cpp
    src/html/html_cherry_dom_parse.cpp
    src/html/html_cherry_sanitize.cpp
    src/html/html_code.cpp
    src/html/html_entities.cpp
    src/html/html_features.cpp
    src/html/html_json_ld.cpp
    src/html/html_markdown.cpp
    src/html/html_markdown_ast.cpp
    src/html/html_markdown_inline.cpp
    src/html/html_media_links.cpp
    src/html/html_parser.cpp
    src/html/html_renderer.cpp
    src/html/html_scan_utils.cpp
    src/html/html_snapshot.cpp
    src/html/html_table.cpp
    src/html/html_topology.cpp
    src/html/html_trace.cpp
    src/model/embedded_weights.cpp
    src/model/math_cherry_v6_runtime.cpp
    src/model/runtime_ops.cpp
    src/model/sxm_format.cpp
    src/engine/article_cherry_v6_features.cpp
    src/engine/article_engine.cpp
    src/engine/article_engine_cherry_v6.cpp
)

target_include_directories(cherry_md_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/html
)

if (MSVC)
    target_compile_options(cherry_md_core PRIVATE /W4)
    if (CHERRY_MD_WERROR)
        target_compile_options(cherry_md_core PRIVATE /WX)
    endif()
else()
    target_compile_options(cherry_md_core PRIVATE -Wall -Wextra -Wpedantic)
    if (CHERRY_MD_WERROR)
        target_compile_options(cherry_md_core PRIVATE -Werror)
    endif()
endif()

if (CHERRY_MD_BUILD_TESTS)
    include(CTest)
    enable_testing()

    add_executable(test_cherry_engine tests/test_cherry_engine.cpp)
    target_link_libraries(test_cherry_engine PRIVATE cherry_md_core)
    target_compile_definitions(test_cherry_engine PRIVATE
        CHERRY_MD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    if (MSVC)
        target_compile_options(test_cherry_engine PRIVATE /W4)
        if (CHERRY_MD_WERROR)
            target_compile_options(test_cherry_engine PRIVATE /WX)
        endif()
    else()
        target_compile_options(test_cherry_engine PRIVATE -Wall -Wextra -Wpedantic)
        if (CHERRY_MD_WERROR)
            target_compile_options(test_cherry_engine PRIVATE -Werror)
        endif()
    endif()

    add_test(NAME test_cherry_engine COMMAND test_cherry_engine)

    find_program(NODE_EXECUTABLE node)
    if (NODE_EXECUTABLE)
        add_test(
            NAME test_extension_wasm_and_ui
            COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_extension_wasm_and_ui.mjs
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
    endif()
endif()
