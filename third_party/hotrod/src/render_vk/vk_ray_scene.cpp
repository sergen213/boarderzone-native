#include "render_vk/vk_ray_scene.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

namespace hr::render::vk {
namespace {

void check(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string("Ray scene: ") + operation + " failed (VkResult " +
                                 std::to_string(result) + ")");
}

VkDeviceSize checkedSum(VkDeviceSize size, VkDeviceSize extra)
{
    if (size > UINT64_MAX - extra)
        throw std::runtime_error("Ray scene: buffer size overflow");
    return size + extra;
}

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
{
    return checkedSum(value, alignment - 1) & ~(alignment - 1);
}

struct BuildDevice {
    VkDevice device;
    VkPhysicalDeviceMemoryProperties memory;
    VkDeviceSize maxBufferSize;
    VkDeviceSize maxAllocationSize;
    VkDeviceSize scratchAlignment;

    BuildDevice(VkPhysicalDevice physicalDevice, VkDevice logicalDevice, std::uint32_t triangleCount)
        : device(logicalDevice)
    {
        VkPhysicalDeviceMaintenance3Properties allocations{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceMaintenance4Properties buffers{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES};
        buffers.pNext = &allocations;
        VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
        limits.pNext = &buffers;
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext = &limits;
        vkGetPhysicalDeviceProperties2(physicalDevice, &properties);
        if (!limits.maxGeometryCount || !limits.maxInstanceCount || triangleCount > limits.maxPrimitiveCount ||
            !limits.minAccelerationStructureScratchOffsetAlignment)
            throw std::runtime_error("Ray scene: course exceeds acceleration structure limits");
        maxBufferSize = buffers.maxBufferSize;
        maxAllocationSize = allocations.maxMemoryAllocationSize;
        scratchAlignment = limits.minAccelerationStructureScratchOffsetAlignment;

        VkFormatProperties format;
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R32G32B32_SFLOAT, &format);
        if (!(format.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR))
            throw std::runtime_error("Ray scene: unsupported float3 vertex format");
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memory);
    }

    std::uint32_t memoryType(const VkMemoryRequirements& requirements, VkMemoryPropertyFlags required) const
    {
        std::uint32_t selected = UINT32_MAX;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            const auto& type = memory.memoryTypes[i];
            if (!(requirements.memoryTypeBits & (1u << i)) || (type.propertyFlags & required) != required ||
                requirements.size > memory.memoryHeaps[type.heapIndex].size)
                continue;
            if (required != VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ||
                (type.propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                return i;
            selected = i;
        }
        if (selected == UINT32_MAX)
            throw std::runtime_error("Ray scene: no suitable memory type");
        return selected;
    }
};

// The general renderer allocator doesn't request device addresses. Use three dedicated
// allocations during loading; only the shared bottom/top level storage survives submission.
struct BuildBuffer {
    VkDevice device;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    bool coherent = false;

    explicit BuildBuffer(VkDevice logicalDevice) : device(logicalDevice) {}
    BuildBuffer(const BuildBuffer&) = delete;
    BuildBuffer& operator=(const BuildBuffer&) = delete;
    ~BuildBuffer()
    {
        if (buffer)
            vkDestroyBuffer(device, buffer, nullptr);
        if (memory)
            vkFreeMemory(device, memory, nullptr);
    }

    void allocate(const BuildDevice& gpu, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags required)
    {
        if (!size || size > gpu.maxBufferSize || size > gpu.maxAllocationSize)
            throw std::runtime_error("Ray scene: invalid buffer size for this device");
        VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        create.size = size;
        create.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkBuffer created;
        check(vkCreateBuffer(device, &create, nullptr, &created), "vkCreateBuffer");
        buffer = created;

        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, buffer, &requirements);
        if (requirements.size > gpu.maxAllocationSize)
            throw std::runtime_error("Ray scene: allocation exceeds device limit");
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.buffer = buffer;
        VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        flags.pNext = &dedicated;
        flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.pNext = &flags;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = gpu.memoryType(requirements, required);
        coherent = gpu.memory.memoryTypes[allocation.memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VkDeviceMemory allocated;
        check(vkAllocateMemory(device, &allocation, nullptr, &allocated), "vkAllocateMemory");
        memory = allocated;
        check(vkBindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory");
    }

    VkDeviceAddress address() const
    {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buffer;
        const auto address = vkGetBufferDeviceAddress(device, &info);
        if (!address)
            throw std::runtime_error("Ray scene: unavailable buffer device address");
        return address;
    }

    void upload(VkDeviceSize offset, const VkAccelerationStructureInstanceKHR& instance,
                std::span<const glm::vec3> vertices) const
    {
        void* mapped;
        check(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        auto* destination = static_cast<std::byte*>(mapped) + offset;
        std::memcpy(destination, &instance, sizeof(instance));
        std::memcpy(destination + sizeof(instance), vertices.data(), vertices.size_bytes());
        VkResult result = VK_SUCCESS;
        if (!coherent) {
            VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
            range.memory = memory;
            range.size = VK_WHOLE_SIZE;
            result = vkFlushMappedMemoryRanges(device, 1, &range);
        }
        vkUnmapMemory(device, memory);
        check(result, "vkFlushMappedMemoryRanges");
    }
};

struct StructureBuild {
    VkDevice device;
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    VkAccelerationStructureBuildRangeInfoKHR range{};
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};

    StructureBuild(VkDevice logicalDevice, VkAccelerationStructureTypeKHR type,
                   const VkAccelerationStructureGeometryKHR& geometry, std::uint32_t primitiveCount)
        : device(logicalDevice)
    {
        info.type = type;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = 1;
        info.pGeometries = &geometry;
        range.primitiveCount = primitiveCount;
        vkGetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                &info, &range.primitiveCount, &sizes);
        if (!sizes.accelerationStructureSize)
            throw std::runtime_error("Ray scene: invalid acceleration structure size");
    }
    StructureBuild(const StructureBuild&) = delete;
    StructureBuild& operator=(const StructureBuild&) = delete;
    ~StructureBuild()
    {
        if (info.dstAccelerationStructure)
            vkDestroyAccelerationStructureKHR(device, info.dstAccelerationStructure, nullptr);
    }

    void create(VkBuffer storage, VkDeviceSize offset)
    {
        VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create.buffer = storage;
        create.offset = offset;
        create.size = sizes.accelerationStructureSize;
        create.type = info.type;
        VkAccelerationStructureKHR created;
        check(vkCreateAccelerationStructureKHR(device, &create, nullptr, &created), "vkCreateAccelerationStructureKHR");
        info.dstAccelerationStructure = created;
    }

    void record(VkCommandBuffer command, VkDeviceAddress scratch)
    {
        info.scratchData.deviceAddress = scratch;
        const auto* ranges = &range;
        vkCmdBuildAccelerationStructuresKHR(command, 1, &info, &ranges);
    }
};

void buildBarrier(VkCommandBuffer command, VkPipelineStageFlags2 nextStage, VkAccessFlags2 nextAccess)
{
    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                            VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    barrier.dstStageMask = nextStage;
    barrier.dstAccessMask = nextAccess;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(command, &dependency);
}

} // namespace

void RayScene::build(VkPhysicalDevice physicalDevice, VkDevice device, std::span<const glm::vec3> triangles,
                     const std::function<void(const std::function<void(VkCommandBuffer)>&)>& immediate)
{
    if (device_)
        throw std::runtime_error("Ray scene: already built");
    if (triangles.empty() || triangles.size() % 3 || triangles.size() > UINT32_MAX)
        throw std::runtime_error("Ray scene: expected complete, nonempty triangle triples within vertex limits");
    const auto triangleCount = static_cast<std::uint32_t>(triangles.size() / 3);
    const BuildDevice gpu(physicalDevice, device, triangleCount);

    // Align the instance's actual device address, not just its buffer offset. The float3
    // stream follows the 64-byte instance and may have a padded glm::vec3 stride.
    constexpr VkDeviceSize instanceAlignment = 16;
    BuildBuffer inputs(device);
    constexpr VkDeviceSize inputOverhead = sizeof(VkAccelerationStructureInstanceKHR) + instanceAlignment - 1;
    inputs.allocate(gpu, checkedSum(triangles.size_bytes(), inputOverhead),
                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    const VkDeviceAddress base = inputs.address();
    const VkDeviceAddress instanceAddress = alignUp(base, instanceAlignment);
    VkAccelerationStructureGeometryKHR mesh{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    mesh.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    mesh.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    mesh.geometry.triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    auto& vertices = mesh.geometry.triangles;
    vertices.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    vertices.vertexData.deviceAddress = instanceAddress + sizeof(VkAccelerationStructureInstanceKHR);
    vertices.vertexStride = sizeof(glm::vec3);
    vertices.maxVertex = static_cast<std::uint32_t>(triangles.size() - 1);
    vertices.indexType = VK_INDEX_TYPE_NONE_KHR;
    VkAccelerationStructureGeometryKHR instances{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    instances.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    instances.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    instances.geometry.instances.data.deviceAddress = instanceAddress;

    // Declare storage first so unwinding always destroys the structures before their backing buffer.
    BuildBuffer storage(device);
    StructureBuild bottom(device, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, mesh, triangleCount);
    StructureBuild top(device, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, instances, 1);
    const VkDeviceSize topOffset = alignUp(bottom.sizes.accelerationStructureSize, 256);
    storage.allocate(gpu, checkedSum(topOffset, top.sizes.accelerationStructureSize),
                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    bottom.create(storage.buffer, 0);
    top.create(storage.buffer, topOffset);

    VkAccelerationStructureDeviceAddressInfoKHR address{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    address.accelerationStructure = bottom.info.dstAccelerationStructure;
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform.matrix[0][0] = instance.transform.matrix[1][1] = instance.transform.matrix[2][2] = 1.0f;
    instance.mask = 0xff;
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = vkGetAccelerationStructureDeviceAddressKHR(device, &address);
    if (!instance.accelerationStructureReference)
        throw std::runtime_error("Ray scene: unavailable bottom-level acceleration structure address");
    inputs.upload(instanceAddress - base, instance, triangles);

    BuildBuffer scratch(device);
    VkDeviceAddress scratchAddress = 0;
    const auto scratchSize = std::max(bottom.sizes.buildScratchSize, top.sizes.buildScratchSize);
    if (scratchSize) {
        scratch.allocate(gpu, checkedSum(scratchSize, gpu.scratchAlignment - 1),
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        scratchAddress = alignUp(scratch.address(), gpu.scratchAlignment);
    }
    // Queue submission makes the completed host writes visible to both builds. The second
    // build reads the first structure and reuses the same scratch space.
    immediate([&](VkCommandBuffer command) {
        bottom.record(command, scratchAddress);
        buildBarrier(command, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                     VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
        top.record(command, scratchAddress);
        buildBarrier(command, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    });

    device_ = device;
    storage_ = std::exchange(storage.buffer, VK_NULL_HANDLE);
    memory_ = std::exchange(storage.memory, VK_NULL_HANDLE);
    bottomLevel_ = std::exchange(bottom.info.dstAccelerationStructure, VK_NULL_HANDLE);
    topLevel_ = std::exchange(top.info.dstAccelerationStructure, VK_NULL_HANDLE);
}

void RayScene::reset()
{
    if (!device_)
        return;
    vkDestroyAccelerationStructureKHR(device_, topLevel_, nullptr);
    vkDestroyAccelerationStructureKHR(device_, bottomLevel_, nullptr);
    vkDestroyBuffer(device_, storage_, nullptr);
    vkFreeMemory(device_, memory_, nullptr);
    topLevel_ = bottomLevel_ = VK_NULL_HANDLE;
    storage_ = VK_NULL_HANDLE;
    memory_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
}

} // namespace hr::render::vk
