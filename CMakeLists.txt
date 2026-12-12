cmake_minimum_required(VERSION 3.20)
project(SONIT LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(sonit
    apps/sonit/main.cpp
    src/terminal/runtime/session.cpp
)
target_include_directories(sonit PRIVATE src)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME terminal_session COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/terminal/session.py $<TARGET_FILE:sonit>)
    endif()
endif()
