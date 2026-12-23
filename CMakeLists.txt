# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# dependencies.lock is made here from dependencies.lock.in, with this
# checkout's own path in it. The component manager records the vendored
# esp_hosted (components/esp_hosted, an override_path) by absolute path; a
# lock naming another checkout's path stops the build. Changing the
# dependencies: VENDOR.md.
get_filename_component(ADSB_SCOPE_ROOT "${CMAKE_CURRENT_LIST_DIR}" REALPATH)
configure_file("${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.in"
               "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock" @ONLY)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(PROJECT_VERSION  "2.0.0")

project(adsb-scope)
