# The Miles Sound System calls the game makes, as a software mixer on an SDL3 audio stream. The game includes
# include/mss.h in place of RAD's.
add_library(miles STATIC src/miles.cpp src/capture.cpp src/decoder.cpp src/hrtf.cpp)
target_include_directories(miles PRIVATE include third_party)
target_link_libraries(miles PRIVATE win_compat)

# build/<dir>/miles/miles_test <game folder>: plays real sounds of the game through the mixer and checks the output.
# SDL3_PREFIX is set by macos/CMakeLists.txt (a per-library prefix); Linux has everything under DEPS.
if(NOT SDL3_PREFIX)
  set(SDL3_PREFIX ${DEPS})
endif()
add_executable(miles_test test/miles_test.cpp)
target_include_directories(miles_test PRIVATE include src ${SDL3_PREFIX}/include)
target_link_libraries(miles_test PRIVATE miles -L${SDL3_PREFIX}/lib -lSDL3 -lpthread -lm)
set_target_properties(miles_test PROPERTIES BUILD_RPATH ${SDL3_PREFIX}/lib)
set_target_properties(miles_test PROPERTIES EXCLUDE_FROM_ALL TRUE)
