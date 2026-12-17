ez_cmake_init()

# Get the name of this folder as the project name
get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_create_target(LIBRARY ${PROJECT_NAME} EXCLUDE_FOLDER_FOR_UNITY Rasterizer/MaskedOcclusionCulling)

target_link_libraries(${PROJECT_NAME}
  PUBLIC
  Core
  RendererFoundation
  Texture
)

if (EZ_3RDPARTY_OZZ_SUPPORT)
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
    ozz
  )
endif()

target_link_libraries(${PROJECT_NAME}
  PRIVATE
  MaskedOcclusionCulling
)

# The GenericMOC implementation skips PCH since it redefines SSE intrinsic names
set_source_files_properties(
  Rasterizer/MaskedOcclusionCulling/GenericMOC.cpp
  PROPERTIES
    SKIP_PRECOMPILE_HEADERS ON
)

# needed for shader structure includes
target_include_directories(${PROJECT_NAME} PRIVATE "${EZ_ROOT}/Data/Base")
