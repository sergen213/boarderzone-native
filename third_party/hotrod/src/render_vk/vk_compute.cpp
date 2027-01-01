#include "render_vk/vk_compute.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace hr::render::vk {
namespace {

constexpr VkPipelineStageFlags2 kWorkStages =
    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
constexpr VkAccessFlags2 kWorkWrites = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
constexpr VkAccessFlags2 kWorkAccess =
    kWorkWrites | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
// How draws read what compute wrote.
constexpr VkPipelineStageFlags2 kDrawStages =
    VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
constexpr VkAccessFlags2 kDrawAccess =
    VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
// Queued work past this is submitted without waiting for a frame.
constexpr std::size_t kMaxQueuedOps = 4096;
constexpr VkDeviceSize kMaxQueuedBytes = 64ull << 20;
constexpr VkDeviceSize kStagingChunk = 256ull << 10;
constexpr std::uint32_t kSetsPerPool = 64;

// The LocalSize execution mode (SPIR-V OpExecutionMode 16, mode 17).
std::array<std::uint32_t, 3> localSize(std::span<const std::uint32_t> spirv)
{
    for (std::size_t i = 5; i < spirv.size() && spirv[i] >> 16; i += spirv[i] >> 16)
        if ((spirv[i] & 0xFFFF) == 16 && spirv[i + 2] == 17)
            return {spirv[i + 3], spirv[i + 4], spirv[i + 5]};
    return {1, 1, 1};
}

void rewind(Allocator& alloc, std::vector<Buffer>& chunks, VkDeviceSize& used)
{
    // Chunks only grow: keep the last one.
    for (std::size_t i = 0; i + 1 < chunks.size(); ++i)
        alloc.destroyBuffer(chunks[i]);
    if (chunks.size() > 1)
        chunks.erase(chunks.begin(), chunks.end() - 1);
    used = 0;
}

} // namespace

void barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
             VkAccessFlags2 dstAccess, std::uint32_t mips, std::uint32_t baseMip)
{
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {aspect, baseMip, mips, 0, 1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                   VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = srcStage;
    mb.srcAccessMask = srcAccess;
    mb.dstStageMask = dstStage;
    mb.dstAccessMask = dstAccess;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

void recordRowCopy(VkCommandBuffer cmd, VkBuffer from, VkDeviceSize offset, VkImage to, VkImageLayout layout,
                   std::uint32_t width, std::uint32_t firstRow, std::uint32_t rowCount)
{
    const bool initialized = layout != VK_IMAGE_LAYOUT_UNDEFINED;
    barrier(cmd, to, VK_IMAGE_ASPECT_COLOR_BIT, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            initialized ? kTextureStages | VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_NONE,
            initialized ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT : VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset.y = static_cast<std::int32_t>(firstRow);
    copy.imageExtent = {width, rowCount, 1};
    vkCmdCopyBufferToImage(cmd, from, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier(cmd, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            kTextureStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

bool ComputeQueue::init(VkDevice device, Allocator& alloc, const VkPhysicalDeviceLimits& limits,
                        VkPipelineCache cache, RendererProfile& profile)
{
    device_ = device;
    alloc_ = &alloc;
    limits_ = &limits;
    cache_ = cache;
    profile_ = &profile;
    bufferSlots_ = std::min({kKernelBuffers, limits.maxPerStageDescriptorStorageBuffers,
                             limits.maxDescriptorSetStorageBuffers});
    textureSlots_ = std::min({kKernelTextures, limits.maxPerStageDescriptorSamplers,
                              limits.maxPerStageDescriptorSampledImages, limits.maxDescriptorSetSamplers,
                              limits.maxDescriptorSetSampledImages});
    const auto setLayout = [&](VkDescriptorType type, std::uint32_t count, VkDescriptorSetLayout& out) {
        std::array<VkDescriptorSetLayoutBinding, std::max(kKernelBuffers, kKernelTextures)> bindings{};
        for (std::uint32_t i = 0; i < count; ++i)
            bindings[i] = {i, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount = count;
        ci.pBindings = bindings.data();
        return vkCreateDescriptorSetLayout(device_, &ci, nullptr, &out) == VK_SUCCESS;
    };
    if (!setLayout(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, bufferSlots_, bufferLayout_) ||
        !setLayout(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureSlots_, textureLayout_))
        return false;
    const VkDescriptorSetLayout sets[] = {bufferLayout_, textureLayout_};
    const VkPushConstantRange constants{VK_SHADER_STAGE_COMPUTE_BIT, 0, kKernelConstantBytes};
    VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    ci.setLayoutCount = 2;
    ci.pSetLayouts = sets;
    ci.pushConstantRangeCount = 1;
    ci.pPushConstantRanges = &constants;
    return vkCreatePipelineLayout(device_, &ci, nullptr, &layout_) == VK_SUCCESS;
}

void ComputeQueue::shutdown()
{
    if (!device_)
        return;
    ops_.clear();
    buffers_.forEach([&](StorageBuffer& b) { alloc_->destroyBuffer(b.data); });
    buffers_.clear();
    for (auto& s : staging_) {
        for (auto& chunk : s.chunks)
            alloc_->destroyBuffer(chunk);
        s = {};
    }
    for (VkPipeline p : kernels_)
        vkDestroyPipeline(device_, p, nullptr);
    kernels_.clear();
    names_.clear();
    bufferSets_.clear();
    textureSets_.clear();
    for (VkDescriptorPool p : pools_)
        vkDestroyDescriptorPool(device_, p, nullptr);
    pools_.clear();
    vkDestroyPipelineLayout(device_, layout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, bufferLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, textureLayout_, nullptr);
    device_ = VK_NULL_HANDLE;
}

ComputeQueue::StorageBuffer& ComputeQueue::get(BufferHandle h)
{
    if (StorageBuffer* b = buffers_.get(h))
        return *b;
    throw std::invalid_argument("Unknown compute buffer");
}

VkBuffer ComputeQueue::vertexBuffer(BufferHandle h)
{
    const StorageBuffer& b = get(h);
    if (!b.vertices)
        throw std::invalid_argument("Compute buffer was not created for vertices");
    return b.data.buffer;
}

VkBuffer ComputeQueue::indirectBuffer(BufferHandle h)
{
    const StorageBuffer& b = get(h);
    if (!b.indirect)
        throw std::invalid_argument("Compute buffer was not created for indirect commands");
    return b.data.buffer;
}

BufferHandle ComputeQueue::createBuffer(const BufferDesc& desc)
{
    if (host_.deviceLost() || !desc.bytes || desc.bytes > limits_->maxStorageBufferRange ||
        (!desc.data.empty() && desc.data.size() != desc.bytes))
        return 0;
    VkBufferUsageFlags usage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (desc.vertices)
        usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (desc.indirect)
        usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    StorageBuffer buffer;
    buffer.bytes = desc.bytes;
    buffer.vertices = desc.vertices;
    buffer.indirect = desc.indirect;
    // vkCmdFillBuffer fills whole words.
    if (!alloc_->createBuffer((VkDeviceSize(desc.bytes) + 3) & ~VkDeviceSize(3), usage, false, buffer.data))
        return 0;
    Buffer staging;
    if (!desc.data.empty()) {
        if (!alloc_->createBuffer(desc.data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging, 0)) {
            alloc_->destroyBuffer(buffer.data);
            return 0;
        }
        std::memcpy(staging.mem.mapped, desc.data.data(), desc.data.size());
        profile_->bufferUploadBytes += desc.data.size();
    }
    host_.immediate([&](VkCommandBuffer cmd) {
        if (staging.buffer) {
            const VkBufferCopy copy{0, 0, desc.data.size()};
            vkCmdCopyBuffer(cmd, staging.buffer, buffer.data.buffer, 1, &copy);
        } else {
            vkCmdFillBuffer(cmd, buffer.data.buffer, 0, VK_WHOLE_SIZE, 0);
        }
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      kWorkStages | kDrawStages, kWorkAccess | kDrawAccess);
    });
    alloc_->destroyBuffer(staging);
    buffer.serial = ++serial_;
    if (!desc.debugName.empty() && vkSetDebugUtilsObjectNameEXT) {
        VkDebugUtilsObjectNameInfoEXT name{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
        name.objectType = VK_OBJECT_TYPE_BUFFER;
        name.objectHandle = std::uint64_t(buffer.data.buffer);
        name.pObjectName = desc.debugName.c_str();
        vkSetDebugUtilsObjectNameEXT(device_, &name);
    }
    ++profile_->bufferCreates;
    return buffers_.add(std::move(buffer));
}

template <class Key>
void ComputeQueue::evict(std::map<Key, CachedSet>& sets, std::uint64_t serial)
{
    std::erase_if(sets, [&](const auto& entry) {
        if (std::ranges::find(entry.first, serial) == entry.first.end())
            return false;
        host_.deferDestroy([device = device_, cached = entry.second] {
            vkFreeDescriptorSets(device, cached.pool, 1, &cached.set);
        });
        return true;
    });
}

void ComputeQueue::textureDestroyed(std::uint64_t serial)
{
    evict(textureSets_, serial);
}

void ComputeQueue::destroyBuffer(BufferHandle h)
{
    StorageBuffer* b = buffers_.get(h);
    if (!b)
        return;
    evict(bufferSets_, b->serial);
    host_.deferDestroy([this, data = b->data]() mutable { alloc_->destroyBuffer(data); });
    buffers_.remove(h);
}

ComputeQueue::Op& ComputeQueue::queue(Op::Kind kind)
{
    Op& op = ops_.emplace_back();
    op.kind = kind;
    return op;
}

void ComputeQueue::bound()
{
    if (host_.inFrame() || (ops_.size() < kMaxQueuedOps && queuedBytes_ < kMaxQueuedBytes))
        return;
    host_.submitQueued({});
    Staging& s = staging_[host_.frameNumber() % kStagingSlices];
    rewind(*alloc_, s.chunks, s.used);
}

void ComputeQueue::updateBuffer(BufferHandle h, std::size_t offset, std::span<const std::byte> bytes)
{
    if (host_.deviceLost())
        return;
    const StorageBuffer& b = get(h);
    if (offset > b.bytes || bytes.size() > b.bytes - offset)
        throw std::out_of_range("Compute buffer update past its end");
    if (bytes.empty())
        return;

    // Copy straight into the staging slice of the frame that will record the update; no frame in flight
    // reads that slice.
    const auto frame = host_.frameNumber();
    Staging& s = staging_[frame % kStagingSlices];
    if (s.frame != frame) {
        rewind(*alloc_, s.chunks, s.used);
        s.frame = frame;
    }
    if (s.chunks.empty() || bytes.size() > s.chunks.back().size - s.used) {
        Buffer chunk;
        const VkDeviceSize size = std::max<VkDeviceSize>(
            {kStagingChunk, bytes.size(), s.chunks.empty() ? 0 : s.chunks.back().size * 2});
        if (!alloc_->createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, chunk, 0))
            throw std::runtime_error("Cannot allocate compute staging memory");
        s.chunks.push_back(chunk);
        s.used = 0;
    }
    std::memcpy(static_cast<std::byte*>(s.chunks.back().mem.mapped) + s.used, bytes.data(), bytes.size());

    Op& op = queue(Op::Kind::update);
    op.source = s.chunks.back().buffer;
    op.sourceOffset = s.used;
    op.target = b.data.buffer;
    op.targetOffset = offset;
    op.size = bytes.size();
    s.used = std::min((s.used + bytes.size() + 15) & ~VkDeviceSize(15), s.chunks.back().size);
    queuedBytes_ += bytes.size();
    profile_->bufferUploadBytes += bytes.size();
    bound();
}

VkPipeline ComputeQueue::build(const KernelSource& source)
{
    const auto size = localSize(source.spirv);
    if (size[0] > limits_->maxComputeWorkGroupSize[0] || size[1] > limits_->maxComputeWorkGroupSize[1] ||
        size[2] > limits_->maxComputeWorkGroupSize[2] ||
        std::uint64_t(size[0]) * size[1] * size[2] > limits_->maxComputeWorkGroupInvocations) {
        std::fprintf(stderr, "[vulkan] kernel %.*s exceeds the device's workgroup size\n", int(source.name.size()),
                     source.name.data());
        return VK_NULL_HANDLE;
    }
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = source.spirv.size_bytes();
    mi.pCode = source.spirv.data();
    VkShaderModule module = VK_NULL_HANDLE;
    auto start = Clock::now();
    if (vkCreateShaderModule(device_, &mi, nullptr, &module) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    profile_->shaderBuildMs += Milliseconds(Clock::now() - start).count();
    ++profile_->shaderBuilds;

    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                module, "main", nullptr};
    ci.layout = layout_;
    VkPipeline pipeline = VK_NULL_HANDLE;
    start = Clock::now();
    const VkResult result = vkCreateComputePipelines(device_, cache_, 1, &ci, nullptr, &pipeline);
    profile_->pipelineBuildMs += Milliseconds(Clock::now() - start).count();
    vkDestroyShaderModule(device_, module, nullptr);
    if (result != VK_SUCCESS) {
        std::fprintf(stderr, "[vulkan] kernel %.*s: pipeline creation failed (%d)\n", int(source.name.size()),
                     source.name.data(), int(result));
        return VK_NULL_HANDLE;
    }
    ++profile_->pipelineBuilds;
    return pipeline;
}

KernelHandle ComputeQueue::kernel(std::string_view name)
{
    if (const auto found = names_.find(name); found != names_.end())
        return found->second;
    if (host_.deviceLost())
        return 0;
    KernelHandle handle = 0;
    if (const KernelSource* source = findKernel(name)) {
        if (const VkPipeline pipeline = build(*source)) {
            kernels_.push_back(pipeline);
            handle = KernelHandle(kernels_.size());
        }
    } else {
        std::fprintf(stderr, "[vulkan] no compute kernel %.*s\n", int(name.size()), name.data());
    }
    names_.emplace(name, handle);
    return handle;
}

ComputeQueue::CachedSet ComputeQueue::allocate(VkDescriptorSetLayout layout)
{
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    // Newest first: older pools are usually full.
    for (auto pool = pools_.rbegin(); pool != pools_.rend(); ++pool) {
        ai.descriptorPool = *pool;
        if (vkAllocateDescriptorSets(device_, &ai, &set) == VK_SUCCESS)
            return {*pool, set};
    }
    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSetsPerPool * kKernelBuffers},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * kKernelTextures}};
    VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    ci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    ci.maxSets = kSetsPerPool;
    ci.poolSizeCount = std::size(sizes);
    ci.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(device_, &ci, nullptr, &ai.descriptorPool) != VK_SUCCESS)
        throw std::runtime_error("Cannot create Vulkan compute descriptor pool");
    pools_.push_back(ai.descriptorPool);
    if (vkAllocateDescriptorSets(device_, &ai, &set) != VK_SUCCESS)
        throw std::runtime_error("Cannot allocate Vulkan compute descriptors");
    return {ai.descriptorPool, set};
}

void ComputeQueue::dispatch(KernelHandle kernel, std::span<const BufferHandle> buffers,
                            std::span<const TextureHandle> textures, std::span<const std::byte> constants,
                            glm::uvec3 groups)
{
    if (host_.deviceLost())
        return;
    if (!kernel || kernel > kernels_.size())
        throw std::invalid_argument("Unknown compute kernel");
    if (buffers.size() > bufferSlots_ || textures.size() > textureSlots_ ||
        constants.size() > kKernelConstantBytes || constants.size() % 4)
        throw std::invalid_argument("Compute dispatch binds more than the kernel slots allow");
    for (int i = 0; i < 3; ++i)
        if (groups[i] > limits_->maxComputeWorkGroupCount[i])
            throw std::invalid_argument("Compute dispatch exceeds the device's workgroup count");

    VkDescriptorSet bufferSet = VK_NULL_HANDLE;
    if (!buffers.empty()) {
        BufferKey key{};
        std::array<VkDescriptorBufferInfo, kKernelBuffers> infos;
        for (std::size_t i = 0; i < buffers.size(); ++i) {
            const StorageBuffer& b = get(buffers[i]);
            key[i] = b.serial;
            infos[i] = {b.data.buffer, 0, VK_WHOLE_SIZE};
        }
        auto found = bufferSets_.find(key);
        if (found == bufferSets_.end()) {
            found = bufferSets_.emplace(key, allocate(bufferLayout_)).first;
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = found->second.set;
            write.descriptorCount = std::uint32_t(buffers.size());
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = infos.data();
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }
        bufferSet = found->second.set;
    }
    VkDescriptorSet textureSet = VK_NULL_HANDLE;
    if (!textures.empty()) {
        TextureKey key{};
        std::array<VkDescriptorImageInfo, kKernelTextures> infos;
        for (std::size_t i = 0; i < textures.size(); ++i) {
            const auto t = host_.computeTexture(textures[i]);
            if (!t)
                throw std::invalid_argument("Unknown compute texture");
            key[i] = t->serial;
            infos[i] = {t->sampler, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        auto found = textureSets_.find(key);
        if (found == textureSets_.end()) {
            found = textureSets_.emplace(key, allocate(textureLayout_)).first;
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = found->second.set;
            write.descriptorCount = std::uint32_t(textures.size());
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = infos.data();
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }
        textureSet = found->second.set;
    }

    Op& op = queue(Op::Kind::dispatch);
    op.pipeline = kernels_[kernel - 1];
    op.buffers = bufferSet;
    op.textures = textureSet;
    op.groups = groups;
    op.constantBytes = std::uint32_t(constants.size());
    std::ranges::copy(constants, op.constants.begin());
    bound();
}

void ComputeQueue::barrier()
{
    if (host_.deviceLost())
        return;
    queue(Op::Kind::barrier);
    bound();
}

void ComputeQueue::copyToTexture(BufferHandle from, std::size_t offset, TextureHandle to, std::uint32_t firstRow,
                                 std::uint32_t rowCount)
{
    if (host_.deviceLost())
        return;
    const StorageBuffer& b = get(from);
    const auto t = host_.computeTexture(to);
    if (!to || !t || !t->streaming)
        throw std::invalid_argument("Compute copies go into single-level streaming textures");
    if (offset % 4 || firstRow > t->height || rowCount > t->height - firstRow || offset > b.bytes ||
        std::size_t(rowCount) * t->width * 4 > b.bytes - offset)
        throw std::out_of_range("Compute texture copy past the end");
    if (!rowCount)
        return;
    Op& op = queue(Op::Kind::texture);
    op.source = b.data.buffer;
    op.sourceOffset = offset;
    op.image = t->image;
    op.width = t->width;
    op.firstRow = firstRow;
    op.rowCount = rowCount;
    bound();
}

bool ComputeQueue::readBuffer(BufferHandle h, std::size_t offset, std::span<std::byte> out)
{
    if (host_.deviceLost())
        return false;
    if (host_.inFrame())
        throw std::logic_error("Compute buffers are read back between frames");
    const StorageBuffer* b = buffers_.get(h);
    if (!b || offset > b->bytes || out.size() > b->bytes - offset)
        return false;
    if (out.empty())
        return true;
    Buffer back;
    if (!alloc_->createBuffer(out.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, back,
                              VK_MEMORY_PROPERTY_HOST_CACHED_BIT))
        return false;
    host_.submitQueued([&](VkCommandBuffer cmd) {
        memoryBarrier(cmd, kWorkStages, kWorkWrites, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferCopy copy{offset, 0, out.size()};
        vkCmdCopyBuffer(cmd, b->data.buffer, back.buffer, 1, &copy);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    });
    Staging& s = staging_[host_.frameNumber() % kStagingSlices];
    rewind(*alloc_, s.chunks, s.used);
    std::memcpy(out.data(), back.mem.mapped, out.size());
    alloc_->destroyBuffer(back);
    return true;
}

void ComputeQueue::record(VkCommandBuffer cmd)
{
    if (ops_.empty())
        return;
    // Both frame slots share the buffers: the previous one may still be writing them or reading vertices.
    memoryBarrier(cmd, kWorkStages | kDrawStages, kWorkWrites, kWorkStages, kWorkAccess);
    // Work since the last barrier: dispatches may overlap, copies are ordered with everything around them.
    bool dispatched = false, copied = false;
    const auto sync = [&] {
        memoryBarrier(cmd, kWorkStages, kWorkWrites, kWorkStages, kWorkAccess);
        dispatched = copied = false;
    };
    VkPipeline bound = VK_NULL_HANDLE;
    for (const Op& op : ops_) {
        switch (op.kind) {
        case Op::Kind::dispatch:
            if (copied)
                sync();
            if (op.pipeline != bound)
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bound = op.pipeline);
            if (op.buffers)
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &op.buffers, 0, nullptr);
            if (op.textures)
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 1, 1, &op.textures, 0, nullptr);
            if (op.constantBytes)
                vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, op.constantBytes,
                                   op.constants.data());
            vkCmdDispatch(cmd, op.groups.x, op.groups.y, op.groups.z);
            dispatched = true;
            break;
        case Op::Kind::update: {
            if (dispatched || copied)
                sync();
            const VkBufferCopy copy{op.sourceOffset, op.targetOffset, op.size};
            vkCmdCopyBuffer(cmd, op.source, op.target, 1, &copy);
            copied = true;
            break;
        }
        case Op::Kind::barrier:
            if (dispatched || copied)
                sync();
            break;
        case Op::Kind::texture:
            if (copied)
                sync();
            recordRowCopy(cmd, op.source, op.sourceOffset, op.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          op.width, op.firstRow, op.rowCount);
            copied = true;
            break;
        }
    }
    memoryBarrier(cmd, kWorkStages, kWorkWrites, kDrawStages, kDrawAccess);
    ops_.clear();
    queuedBytes_ = 0;
}

} // namespace hr::render::vk
