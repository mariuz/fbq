cmake_minimum_required(VERSION 3.20)
project(fbq LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Firebird's client headers (firebird/Interface.h, ibase.h).
set(FIREBIRD_INCLUDE_DIR "/opt/firebird/include" CACHE PATH "Directory holding firebird/Interface.h")
set(FIREBIRD_LIB_DIR "/opt/firebird/lib" CACHE PATH "Directory holding libfbclient, added to the runtime path")

# fb-cpp (https://github.com/asfernandes/fb-cpp) is a submodule, compiled in:
#   git submodule update --init
# It needs the Boost HEADERS only (Boost.DLL loads fbclient, Boost.Multiprecision
# carries INT128 / DECFLOAT): BOOST_DLL_USE_STD_FS makes Boost.DLL use
# std::filesystem, so no compiled Boost library is linked.
set(FBCPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/fb-cpp/src")
if(NOT EXISTS "${FBCPP_DIR}/fb-cpp/fb-cpp.h")
    message(FATAL_ERROR "extern/fb-cpp is empty: run `git submodule update --init`")
endif()
find_package(Boost REQUIRED)
find_package(Threads REQUIRED)

file(GLOB FBCPP_SOURCES "${FBCPP_DIR}/fb-cpp/*.cpp")
add_library(fbcpp STATIC ${FBCPP_SOURCES})
target_include_directories(fbcpp PUBLIC "${FBCPP_DIR}" "${FIREBIRD_INCLUDE_DIR}")
target_compile_definitions(fbcpp PUBLIC BOOST_DLL_USE_STD_FS)
target_link_libraries(fbcpp PUBLIC Boost::headers ${CMAKE_DL_LIBS} Threads::Threads)

add_executable(fbq
    src/main.cpp
    src/cells.cpp
    src/lexer.cpp
    src/session.cpp
    src/statement.cpp
    src/edit.cpp
    src/extract.cpp
    src/format.cpp
    src/help.cpp
    src/interactive.cpp
    src/meta.cpp
    src/show.cpp
    src/stats.cpp)
target_compile_options(fbq PRIVATE -Wall)
target_link_libraries(fbq PRIVATE fbcpp)

# Line editing and history at a terminal: GNU readline, or libedit's readline
# interface, when one is installed.  Without it fbq reads plain lines.
option(FBQ_LINE_EDITING "Use readline or libedit at a terminal, when found" ON)
if(FBQ_LINE_EDITING)
    find_path(FBQ_READLINE_INCLUDE readline/readline.h)
    find_library(FBQ_READLINE_LIBRARY NAMES readline edit)
    if(FBQ_READLINE_INCLUDE AND FBQ_READLINE_LIBRARY)
        message(STATUS "fbq: line editing with ${FBQ_READLINE_LIBRARY}")
        target_compile_definitions(fbq PRIVATE FBQ_HAVE_READLINE)
        target_include_directories(fbq PRIVATE "${FBQ_READLINE_INCLUDE}")
        target_link_libraries(fbq PRIVATE "${FBQ_READLINE_LIBRARY}")
    else()
        message(STATUS "fbq: readline not found, plain line input at a terminal")
    endif()
endif()
set_target_properties(fbq PROPERTIES BUILD_RPATH "${FIREBIRD_LIB_DIR}" INSTALL_RPATH "${FIREBIRD_LIB_DIR}")
install(TARGETS fbq RUNTIME DESTINATION bin)
