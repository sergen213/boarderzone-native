// Compute: kernels, storage buffers, and the work queued for the next recorded command buffer. Calls only
// store commands (the previous frame may still be executing); the renderer records them ahead of its draws,
// where the barriers order them against both frame slots, which share the buffers and textures.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <volk.h>

#include "render/kernels.h"
#include "render/renderer.h"
#include "render_vk/vk_alloc.h"
#include "render_vk/vk_pool.h"

namespace hr::render::vk {

inline constexpr std::uint32_t kFramesInFlight = 2;
// One slice more than frames in flight: the slice of the frame being prepared is idle.
inline constexpr std::uint32_t kStagingSlices = kFramesInFlight + 1;
// Every stage that samples material and streamed textures.
inline constexpr VkPipelineStageFlags2 kTextureStages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

void barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
             VkAccessFlags2 dstAccess, std::uint32_t mips = 1, std::uint32_t baseMip = 0);
void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                   VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

// Tightly packed RGBA8 rows from a buffer into a single-level sampled image (UNDEFINED before its first
// upload), ordered after earlier copies and sampling. The image ends up ready for sampling.
void recordRowCopy(VkCommandBuffer cmd, VkBuffer from, VkDeviceSize offset, VkImage to, VkImageLayout layout,
                   std::uint32_t width, std::uint32_t firstRow, std::uint32_t rowCount);

struct ComputeTexture {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::uint64_t serial = 0;
    std::uint32_t width = 0, height = 0;
    bool streaming = false;
};

// What compute needs from the renderer that owns it.
class ComputeHost {
public:
    virtual std::optional<ComputeTexture> computeTexture(TextureHandle h) = 0; // 0 => white
    virtual bool inFrame() const = 0;
    virtual std::uint64_t frameNumber() const = 0;
    virtual bool deviceLost() const = 0;
    // Runs fn once the GPU has finished all work recorded or queued so far.
    virtual void deferDestroy(std::function<void()> fn) = 0;
    // Submits a command buffer and waits for it.
    virtual void immediate(const std::function<void(VkCommandBuffer)>& record) = 0;
    // Outside a frame: submits the pending texture uploads, the queued work, then `after`, and waits.
    virtual void submitQueued(const std::function<void(VkCommandBuffer)>& after) = 0;

protected:
    ~ComputeHost() = default;
};

class ComputeQueue final : public Compute {
public:
    explicit ComputeQueue(ComputeHost& host) : host_(host) {}

    bool init(VkDevice device, Allocator& alloc, const VkPhysicalDeviceLimits& limits, VkPipelineCache cache,
              RendererProfile& profile);
    void shutdown(); // the device is idle

    BufferHandle createBuffer(const BufferDesc& desc) override;
    void updateBuffer(BufferHandle h, std::size_t offset, std::span<const std::byte> bytes) override;
    void destroyBuffer(BufferHandle h) override;
    KernelHandle kernel(std::string_view name) override;
    void dispatch(KernelHandle kernel, std::span<const BufferHandle> buffers, std::span<const TextureHandle> textures,
                  std::span<const std::byte> constants, glm::uvec3 groups) override;
    void barrier() override;
    void copyToTexture(BufferHandle from, std::size_t offset, TextureHandle to, std::uint32_t firstRow,
                       std::uint32_t rowCount) override;
    bool readBuffer(BufferHandle h, std::size_t offset, std::span<std::byte> out) override;

    bool pending() const { return !ops_.empty(); }
    // Records the queued work in call order; later draws may read what it wrote as vertices.
    void record(VkCommandBuffer cmd);
    void discard() { ops_.clear(); } // device lost
    VkBuffer vertexBuffer(BufferHandle h); // throws unless the buffer was created for vertices
    VkBuffer indirectBuffer(BufferHandle h); // throws unless the buffer was created for commands
    void textureDestroyed(std::uint64_t serial);

private:
    struct StorageBuffer {
        Buffer data;
        std::uint64_t serial = 0;
        std::size_t bytes = 0;
        bool vertices = false;
        bool indirect = false;
    };
    struct Op {
        enum class Kind : std::uint8_t { dispatch, update, barrier, texture };
        Kind kind = Kind::barrier;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorSet buffers = VK_NULL_HANDLE, textures = VK_NULL_HANDLE;
        glm::uvec3 groups{};
        std::uint32_t constantBytes = 0;
        std::array<std::byte, kKernelConstantBytes> constants;
        VkBuffer source = VK_NULL_HANDLE, target = VK_NULL_HANDLE; // update and texture copies
        VkDeviceSize sourceOffset = 0, targetOffset = 0, size = 0;
        VkImage image = VK_NULL_HANDLE;
        std::uint32_t width = 0, firstRow = 0, rowCount = 0;
    };
    struct Staging {
        std::vector<Buffer> chunks;
        VkDeviceSize used = 0; // of the last chunk
        std::uint64_t frame = ~0ull;
    };
    struct CachedSet {
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    using BufferKey = std::array<std::uint64_t, kKernelBuffers>;   // serials by slot, 0 = unbound
    using TextureKey = std::array<std::uint64_t, kKernelTextures>;

    StorageBuffer& get(BufferHandle h);
    VkPipeline build(const KernelSource& source);
    CachedSet allocate(VkDescriptorSetLayout layout);
    template <class Key> void evict(std::map<Key, CachedSet>& sets, std::uint64_t serial);
    Op& queue(Op::Kind kind);
    // Keeps the queue bounded while no frame is being drawn (minimised window).
    void bound();

    ComputeHost& host_;
    VkDevice device_ = VK_NULL_HANDLE;
    Allocator* alloc_ = nullptr;
    const VkPhysicalDeviceLimits* limits_ = nullptr;
    VkPipelineCache cache_ = VK_NULL_HANDLE;
    RendererProfile* profile_ = nullptr;
    std::uint32_t bufferSlots_ = 0, textureSlots_ = 0;
    VkDescriptorSetLayout bufferLayout_ = VK_NULL_HANDLE, textureLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::vector<VkPipeline> kernels_;
    std::map<std::string, KernelHandle, std::less<>> names_;
    Pool<StorageBuffer> buffers_;
    std::uint64_t serial_ = 0;
    std::vector<VkDescriptorPool> pools_;
    std::map<BufferKey, CachedSet> bufferSets_;
    std::map<TextureKey, CachedSet> textureSets_;
    std::array<Staging, kStagingSlices> staging_;
    std::vector<Op> ops_;
    VkDeviceSize queuedBytes_ = 0;
};

} // namespace hr::render::vk
