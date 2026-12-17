# ezEngine: Replaces the upstream CMakeLists.txt. Builds only the library sources (SSE2, SSE4.1 and AVX2) as an ez target,
# without the AVX-512 version, CullingThreadpool, FrameRecorder, samples and tests.

ez_cmake_init()

get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_pull_compiler_and_architecture_vars()
ez_pull_platform_vars()
if (NOT EZ_CMAKE_ARCHITECTURE_X86 OR NOT (EZ_CMAKE_PLATFORM_WINDOWS_DESKTOP OR EZ_CMAKE_PLATFORM_LINUX))
  # GenericMOC only needs the public interface and shared algorithm on platforms without native MOC support.
  add_library(${PROJECT_NAME} INTERFACE IMPORTED GLOBAL)
  target_include_directories(${PROJECT_NAME} INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
  return()
endif()

# Only include library source files, exclude samples, tests, tools and build files
file(GLOB MOC_SOURCE_FILES
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.inl"
)

ez_create_target(STATIC_LIBRARY ${PROJECT_NAME} NO_EZ_PREFIX NO_UNITY NO_PCH NO_WARNINGS_AS_ERRORS MANUAL_SOURCE_FILES "${MOC_SOURCE_FILES}")

# Enables the ezEngine modifications that are kept next to the original code with #ifdef EZ_CUSTOM_CHANGES.
target_compile_definitions(${PROJECT_NAME} PRIVATE EZ_CUSTOM_CHANGES)

# Set per-file SIMD compile flags. The SSE file must not use instructions beyond SSE4.1, even if the engine is built
# with AVX enabled, since its code runs on CPUs without AVX. -mxsave is needed for _xgetbv in the CPU feature detection.
if (MSVC)
  set_source_files_properties(MaskedOcclusionCullingAVX2.cpp PROPERTIES COMPILE_FLAGS "/arch:AVX2")
  set_source_files_properties(MaskedOcclusionCulling.cpp PROPERTIES COMPILE_FLAGS "/arch:SSE2")
else()
  set_source_files_properties(MaskedOcclusionCullingAVX2.cpp PROPERTIES COMPILE_FLAGS "-mavx2 -mfma -msse4.1 -mxsave" SKIP_PRECOMPILE_HEADERS ON)
  set_source_files_properties(MaskedOcclusionCulling.cpp PROPERTIES COMPILE_FLAGS "-mno-avx -mno-avx2 -mno-fma -mno-fma4 -mno-f16c -mno-bmi -mno-bmi2 -msse4.1 -mxsave" SKIP_PRECOMPILE_HEADERS ON)
endif()

target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
