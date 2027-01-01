# Vulkan 1.3 backend. Shaders are the GLSL 450 sources shared with the GL backend (src/render/shaders),
# compiled here with glslc -DVULKAN into SPIR-V word lists embedded in the library.
set(HR_VK_SHADER_DIR ${PROJECT_SOURCE_DIR}/src/render/shaders)
set(HR_VK_SPV_DIR ${CMAKE_CURRENT_BINARY_DIR}/spv)
file(MAKE_DIRECTORY ${HR_VK_SPV_DIR})
set(HR_VK_SPV)
foreach(stage scene.vert scene.frag shadow.vert shadow.frag sprite.vert sprite.frag post.vert post.frag ray.frag)
    set(out ${HR_VK_SPV_DIR}/${stage}.spv.inc)
    set(source ${HR_VK_SHADER_DIR}/${stage})
    if(stage STREQUAL "ray.frag")
        # EXT_ray_query requires GLSL 4.60. Keep the shared raster shader
        # compilable by 4.5 drivers, including its original #version line.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HR_VK_SHADER_DIR}/scene.frag)
        file(READ ${HR_VK_SHADER_DIR}/scene.frag scene)
        string(REPLACE "#version 450" "#version 460\n#define RAY_SHADOWS" ray "${scene}")
        set(source ${HR_VK_SPV_DIR}/ray.frag)
        file(GENERATE OUTPUT ${source} CONTENT "${ray}")
    endif()
    add_custom_command(
        OUTPUT ${out}
        COMMAND ${HR_GLSLC} --target-env=vulkan1.3 -O -Werror -mfmt=num -MD -MF ${out}.d
                -o ${out} ${source}
        DEPENDS ${source}
        DEPFILE ${out}.d
        COMMENT "glslc ${stage} (Vulkan)"
        VERBATIM)
    list(APPEND HR_VK_SPV ${out})
endforeach()

add_library(hr_render_vk STATIC vk_renderer.cpp vk_compute.cpp vk_alloc.cpp vk_ray_scene.cpp ${HR_VK_SPV})
target_include_directories(hr_render_vk PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
# Vulkan idiom `VkFooInfo ci{VK_STRUCTURE_TYPE_...}` zero-fills the rest on purpose.
target_compile_options(hr_render_vk PRIVATE -Wno-missing-field-initializers)
# hr_render provides canvas.h helpers (cyclic static dependency with hr_render is fine in CMake).
target_link_libraries(hr_render_vk PUBLIC hr_render_api PRIVATE hr_render hr_volk)
set_property(GLOBAL APPEND PROPERTY HR_TEST_LIBS hr_render_vk)
