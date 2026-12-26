cmake_minimum_required(VERSION 3.16)

# For a CMake project that does not use libnima. In your CMakeLists.txt:
#
#   add_subdirectory(osal)
#   add_subdirectory(power-meter)
#   target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::pm)
#
# INTERFACE on purpose, the same kind of target libnima writes: pm.c is
# compiled as part of your own target, so it finds main.h and the HAL with your
# include paths and defines. The host tests are a project of their own, in test/.

add_library(pm_lib INTERFACE)
add_library(nimaltd::pm ALIAS pm_lib)

target_sources(pm_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/pm.c)
target_include_directories(pm_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(pm_lib INTERFACE c_std_11)

# pm_read() waits through osal. Add it to the build as well, with
# add_subdirectory(osal), before or after this one.
target_link_libraries(pm_lib INTERFACE nimaltd::osal)
