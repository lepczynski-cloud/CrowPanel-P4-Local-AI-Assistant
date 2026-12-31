cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET esp32p4)
file(READ "${CMAKE_CURRENT_LIST_DIR}/VERSION" PROJECT_VER)
string(STRIP "${PROJECT_VER}" PROJECT_VER)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(local_desk_ai_pro)

# Some libjpeg-turbo component releases install their public headers from an
# ExternalProject. Guarantee that those generated files exist before main.c
# and jpeg_preview.c are compiled, including direct idf.py builds.
if(TARGET jpegturbo_proj)
    idf_component_get_property(hector_main main COMPONENT_LIB)
    add_dependencies(${hector_main} jpegturbo_proj)
endif()
