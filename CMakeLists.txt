cmake_minimum_required(VERSION 3.22)
project(CALevelGen LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


if(EMSCRIPTEN)
    #Support C++ threads, which run as Web Workers on a shared WASM heap.
    #This must come before any targets, because every object file has to agree on it,
    #   including third-party libraries.
    #The page must be "cross-origin isolated" for this to work; see web/coi-serviceworker.js.
    add_compile_options(-pthread)
    add_link_options(-pthread)
endif()


list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(Dependencies)


#Core logic: plain C++ with no Emscripten dependencies, so it also builds natively.
add_library(core "src/CA_LayeredMoore.cpp" "src/Utils.cpp" "src/Moore2DDatabase/Moore2DDatabase.cpp" "src/Renderer.cpp")
target_include_directories(core PUBLIC src)
target_link_libraries(core PUBLIC glm::glm xtensor pcg::pcg)
target_link_libraries(core PRIVATE dearimgui::dearimgui imguiknobs::imguiknobs)

add_executable(app app/main.cpp src/Interface.cpp)
target_link_libraries(app PRIVATE core dearimgui::dearimgui imguiknobs::imguiknobs)
if(NOT EMSCRIPTEN)
    #SDL2main supplies the real WinMain()/main() and calls ours.
    target_link_libraries(app PRIVATE SDL2::SDL2main libglew_static)
endif()


if(EMSCRIPTEN)
    #Produces index.html, index.js and index.wasm in the build folder.
    set_target_properties(app PROPERTIES OUTPUT_NAME index SUFFIX ".html")

    #WebGL 2 only (i.e. OpenGL ES 3). These are linker settings; emcc ignores them when compiling.
    #   (SDL2 comes from the dearimgui target.)
    target_link_options(app PRIVATE "SHELL:-s MIN_WEBGL_VERSION=2" "SHELL:-s MAX_WEBGL_VERSION=2")

    #Let the WASM heap grow past its initial size (16MB) instead of aborting.
    #   Growing replaces the heap's ArrayBuffer, so JS must not hold onto views of it between calls.
    target_link_options(app PRIVATE "SHELL:-s ALLOW_MEMORY_GROWTH=1")

    #Create this many Web Workers before main(), so that new threads can start immediately.
    #   Otherwise a thread can't start until main() returns to the browser, and waiting on it deadlocks.
    #   Keep this at or above the number of threads that are ever alive at once.
    target_link_options(app PRIVATE "SHELL:-s PTHREAD_POOL_SIZE=2")

    #The shell file is applied at link time, so relink whenever it changes.
    #   SHELL: keeps the flag and its value together, since CMake de-duplicates options.
    set(shellFile ${PROJECT_SOURCE_DIR}/web/shell.html)
    target_link_options(app PRIVATE "SHELL:--shell-file ${shellFile}")
    set_target_properties(app PROPERTIES LINK_DEPENDS ${shellFile})

    #The page loads this script to enable threads on hosts like GitHub Pages.
    #   When publishing, upload it along with index.html, index.js and index.wasm.
    configure_file(${PROJECT_SOURCE_DIR}/web/coi-serviceworker.js
                   ${CMAKE_CURRENT_BINARY_DIR}/coi-serviceworker.js
                   COPYONLY)

    #Build, then serve and open the page: cmake --build --preset serve
    add_custom_target(serve
        COMMAND emrun --port 8080 $<TARGET_FILE:app>
        DEPENDS app
        USES_TERMINAL
        VERBATIM)
endif()
