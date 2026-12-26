#pragma once

#include <functional>
#include <span>

#include <glm/glm.hpp>
#include <volk.h>

namespace hr::render::vk {

// One static world-space mesh and an identity instance for fragment shader ray queries.
class RayScene {
public:
    RayScene() = default;
    RayScene(const RayScene&) = delete;
    RayScene& operator=(const RayScene&) = delete;
    ~RayScene() { reset(); }

    // The callback must submit on the rendering queue and wait for completion before returning.
    void build(VkPhysicalDevice physicalDevice, VkDevice device, std::span<const glm::vec3> triangles,
               const std::function<void(const std::function<void(VkCommandBuffer)>&)>& immediate);
    VkAccelerationStructureKHR handle() const { return topLevel_; }

    // Call after the last use completes and before destroying the device.
    void reset();

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkBuffer storage_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkAccelerationStructureKHR bottomLevel_ = VK_NULL_HANDLE;
    VkAccelerationStructureKHR topLevel_ = VK_NULL_HANDLE;
};

} // namespace hr::render::vk
