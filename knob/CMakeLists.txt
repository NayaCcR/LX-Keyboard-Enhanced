cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/version.cmake)
if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" VERSION_EQUAL "5.5.6")
    message(FATAL_ERROR "ESP-IDF 5.5.6 is required; select it with IDF_PATH")
endif()
set(LX_BASE_VER "1.0.5_patch1")
if(NOT DEFINED LX_GIT_USER OR "${LX_GIT_USER}" STREQUAL "")
    execute_process(
        COMMAND git config user.name
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE LX_GIT_USER
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
endif()
string(REGEX REPLACE "[^A-Za-z0-9_-]" "" LX_GIT_USER "${LX_GIT_USER}")
if("${LX_GIT_USER}" STREQUAL "")
    set(LX_GIT_USER "Anon")
endif()
string(LENGTH "${LX_GIT_USER}" _lx_git_user_len)
if(_lx_git_user_len GREATER 10)
    string(SUBSTRING "${LX_GIT_USER}" 0 10 LX_GIT_USER)
endif()
string(TIMESTAMP LX_BUILD_DATE "%y%m%d")
set(PROJECT_VER "v${LX_BASE_VER}_${LX_GIT_USER}_${LX_BUILD_DATE}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lx_knob_idf)
