// Compute kernels built by hr_embed_kernels (kernels.cmake) and their lookup by name, shared by both backends.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace hr::render {

// Most a dispatch may bind; a device with lower per-stage limits narrows the slots.
inline constexpr unsigned kKernelBuffers = 16;
inline constexpr unsigned kKernelTextures = 8;
inline constexpr unsigned kKernelConstantBytes = 128;

struct KernelSource {
    std::string_view name;                // "stem" or "stem:VARIANT"
    const char* glsl;                     // OpenGL source with the binding macros
    std::span<const std::uint32_t> spirv; // Vulkan
};

std::span<const KernelSource> builtinKernels(); // src/kernels
// Tables of tests and tools. Add them before the first lookup of their names.
void addKernels(std::span<const KernelSource> table);
const KernelSource* findKernel(std::string_view name);

} // namespace hr::render
