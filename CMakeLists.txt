cmake_minimum_required(VERSION 3.20)
project(nsmbud CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The translated code must never be built with fast-math or fused multiply-add contraction:
# the game's maths has to round exactly like the console's CPU.
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -ffp-contract=off -fno-fast-math -w")
set(CMAKE_CXX_FLAGS_RELEASE "-O1")
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
file(GLOB GENERATED CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/out/*.cpp")
file(GLOB RUNTIME CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/runtime/*.cpp")
if(NOT GENERATED)
  message(FATAL_ERROR "out/ is empty: run the lift step first (see README.txt)")
endif()
add_executable(nsmbud ${GENERATED} ${RUNTIME})
# clang 23.1.7 crashes in its tail-call-elimination pass on a few very large generated functions,
# and which chunk file holds them changes whenever the lift step finds more functions.
# So tail-call optimisation is switched off for every generated file.
set_source_files_properties(${GENERATED} PROPERTIES COMPILE_OPTIONS "-fno-optimize-sibling-calls")
target_include_directories(nsmbud PRIVATE runtime third_party/vulkan)
if(WIN32)
  target_link_libraries(nsmbud PRIVATE user32 gdi32 dbghelp winmm)
  # line tables for the runtime (not for the huge generated code) and a .pdb next to the exe, so a crash report can name the function and line
  # clang 23.1.7 also crashed in its optimizer (tail-call pass) on gpu_vk.cpp, so the runtime gets the same switch as the generated code
  set_source_files_properties(${RUNTIME} PROPERTIES COMPILE_OPTIONS "-gline-tables-only;-fno-optimize-sibling-calls")
  # the same optimiser crash (inliner pass, identical stack) hit gpu_vk.cpp and nvn_gpu.cpp, so inlining is switched off for those two files
  # patch 288: the drawing code (gpu_vk.cpp, nvn_gpu.cpp) is now compiled with optimisation, because without it the drawing replay was the slowest part of a frame.
  # If the compiler crashes on them again, Build-Game.bat builds once more with -DNSMBUD_SAFE_GPU=ON, which brings back the old safe switches below.
  option(NSMBUD_SAFE_GPU "compile the drawing code without optimisation (slow, but never crashes the compiler)" OFF)
  if(NSMBUD_SAFE_GPU)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/runtime/nvn_gpu.cpp
        PROPERTIES COMPILE_OPTIONS "-gline-tables-only;-fno-optimize-sibling-calls;-fno-inline")
    set_source_files_properties(${CMAKE_SOURCE_DIR}/runtime/gpu_vk.cpp
        PROPERTIES COMPILE_OPTIONS "-gline-tables-only;-fno-optimize-sibling-calls;-O0")
  endif()
  target_link_options(nsmbud PRIVATE -Wl,/DEBUG)
endif()
if(WIN32)
  # the launcher: choose the game file and keys, save, desktop shortcut, play
  add_executable(nsmbud-launcher WIN32 launcher/launcher.cpp)
  target_link_libraries(nsmbud-launcher PRIVATE user32 gdi32 shell32 ole32 oleaut32 comdlg32 comctl32 uuid winhttp)
endif()
if(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(nsmbud PRIVATE Threads::Threads)
endif()
