# Standalone renderer subset from hotrod-native, pinned in docs/reuse-matrix.md.
# A subproject keeps upstream PROJECT_SOURCE_DIR paths local to this snapshot.
project(boarderzone_renderer LANGUAGES C CXX)
find_package(Vulkan REQUIRED COMPONENTS glslc)
set(HR_GLSLC "${Vulkan_GLSLC_EXECUTABLE}")
add_library(hr_volk STATIC volk/volk.c)
target_include_directories(hr_volk SYSTEM PUBLIC volk)
target_compile_definitions(hr_volk PUBLIC VK_NO_PROTOTYPES)
target_link_libraries(hr_volk PUBLIC Vulkan::Headers ${CMAKE_DL_LIBS})
set_property(TARGET hr_volk PROPERTY C_CLANG_TIDY "")
add_subdirectory(src/render)
add_subdirectory(src/render_gl)
add_subdirectory(src/render_vk)
target_link_libraries(hr_render PRIVATE hr_render_gl hr_render_vk)
