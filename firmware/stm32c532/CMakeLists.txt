cmake_minimum_required(VERSION 3.16)
project(suixing_sxr1_receiver LANGUAGES C)

# Portable receive library only. No startup, linker script, HAL or board IO.
add_library(suixing_sxr1 STATIC src/sxr1.c src/sxr1_receiver.c)
target_include_directories(suixing_sxr1 PUBLIC include)
target_compile_features(suixing_sxr1 PUBLIC c_std_11)
set_target_properties(suixing_sxr1 PROPERTIES C_EXTENSIONS OFF)
