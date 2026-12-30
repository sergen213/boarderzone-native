// Vulkan 1.3 implementation of IRenderer. Mirrors the GL backend: shared GLSL sources (compiled with
// -DVULKAN), CPU-built mip chains (render/canvas.h), identical draw ordering/sorting and blend state.
//
// Frame structure: everything renders into an offscreen RGBA8 UNORM colour target (+ D32 depth, optional
// MSAA colour/depth resolved into it). endFrame blits it to the acquired swapchain image. readback() copies
// the offscreen target, which therefore always holds the last presented frame. Hidden windows skip
// acquire/present entirely (offscreen-only), so self-tests never block on an unmapped surface.
#include "render_vk/vk_renderer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <tuple>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <SDL3/SDL_video.h>
#include <SDL3/SDL_vulkan.h>
#include <glm/gtc/type_ptr.hpp>
#include <volk.h>

#include "render/canvas.h"
#include "render/pass_queries.h"
#include "render/shader_interface.h"
#include "render_vk/vk_alloc.h"
#include "render_vk/vk_ray_scene.h"

namespace hr::render::vk {

namespace {

const std::uint32_t kSceneVert[] = {
#include "spv/scene.vert.spv.inc"
};
const std::uint32_t kSceneFrag[] = {
#include "spv/scene.frag.spv.inc"
};
const std::uint32_t kRayFrag[] = {
#include "spv/ray.frag.spv.inc"
};
const std::uint32_t kShadowVert[] = {
#include "spv/shadow.vert.spv.inc"
};
const std::uint32_t kShadowFrag[] = {
#include "spv/shadow.frag.spv.inc"
};
const std::uint32_t kSpriteVert[] = {
#include "spv/sprite.vert.spv.inc"
};
const std::uint32_t kSpriteFrag[] = {
#include "spv/sprite.frag.spv.inc"
};
const std::uint32_t kPostVert[] = {
#include "spv/post.vert.spv.inc"
};
const std::uint32_t kPostFrag[] = {
#include "spv/post.frag.spv.inc"
};

std::atomic<std::uint32_t> g_validationMessages{0};

constexpr std::uint32_t kFramesInFlight = 2;
constexpr std::uint32_t kTextureStagingSlices = kFramesInFlight + 1;
constexpr VkPipelineStageFlags2 kMaterialTextureStages =
    VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkDeviceSize kRingChunkSize = 8ull << 20;
// Shaders negate clip y (positive-height viewport). Vulkan area sign is defined in y-down framebuffer space, so
// the y negation and the y-down axis cancel: GL CCW front faces stay VK_FRONT_FACE_COUNTER_CLOCKWISE (verified
// against the GL backend with tools/rendercompare).
constexpr VkFrontFace kFrontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

// Alpha rejection is in the shader; depth writes are chosen per draw.
// Only the attachment equation distinguishes these pipelines.
BlendMode attachmentBlend(BlendMode blend)
{
    switch (blend) {
    case BlendMode::AlphaTest: return BlendMode::Opaque;
    case BlendMode::SumCoverage: return BlendMode::Sum;
    case BlendMode::AlphaCoverage: return BlendMode::AlphaBlend;
    default: return blend;
    }
}

void blendState(BlendMode b, VkPipelineColorBlendAttachmentState& cb)
{
    auto set = [&](VkBlendFactor src, VkBlendFactor dst) {
        cb.blendEnable = VK_TRUE;
        cb.srcColorBlendFactor = cb.srcAlphaBlendFactor = src;
        cb.dstColorBlendFactor = cb.dstAlphaBlendFactor = dst;
        cb.colorBlendOp = cb.alphaBlendOp = VK_BLEND_OP_ADD;
    };
    switch (b) {
    case BlendMode::Sum: set(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE); break;
    case BlendMode::AlphaBlend: set(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA); break;
    case BlendMode::Premultiplied: set(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA); break;
    case BlendMode::Additive: set(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE); break;
    case BlendMode::Modulate: set(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO); break;
    case BlendMode::InverseModulate: set(VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR); break;
    default: cb.blendEnable = VK_FALSE; break;
    }
}

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
{
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        ++g_validationMessages;
        std::fprintf(stderr, "[vulkan-validation] %s\n", data && data->pMessage ? data->pMessage : "(null)");
    }
    return VK_FALSE;
}

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    Allocation mem;
    VkDeviceSize size = 0;
};

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    Allocation mem;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

struct TextureRows {
    std::uint32_t first = 0, end = 0; // half-open
    std::uint32_t count() const { return end - first; }
};

struct TextureStream {
    Buffer staging;
    TextureRows pendingRows;
};

struct Texture {
    Image img;
    VkSampler sampler = VK_NULL_HANDLE;
    VkSampler isoSampler = VK_NULL_HANDLE; // same filtering without anisotropy (sprites, !Material::anisotropic)
    std::uint32_t width = 0, height = 0, mips = 1;
    MipRounding mipRounding = MipRounding::Nearest;
    std::uint64_t serial = 0;
    std::unique_ptr<TextureStream> stream;

    std::size_t rowBytes() const { return std::size_t(width) * 4; }
    std::size_t byteSize() const { return rowBytes() * height; }
    VkDeviceSize stagingOffset(std::uint64_t frame) const { return (frame % kTextureStagingSlices) * byteSize(); }
};

// The front version supplies all draws until the next update. Its most
// recent draw, not its upload, determines when the bytes can be reused.
struct MeshVersion {
    Buffer data;
    std::uint64_t reusableFrame = 0;
};

struct Mesh {
    Buffer vb, ib;
    std::uint32_t vertexCount = 0, indexCount = 0;
    PrimitiveTopology topology = PrimitiveTopology::Triangles;
    bool dynamic = false;
    bool fixedIndices = false; // Retained vertices use the same separate ib on every draw.
    std::vector<MeshVersion> versions; // Only for dynamic geometry retained between updates.
    // Other dynamic meshes: CPU copy streamed into the ring on the first draw each frame.
    std::vector<Vertex> cpuVertices;
    std::vector<std::uint32_t> cpuIndices;
    std::uint64_t streamedFrame = ~0ull;
    VkBuffer streamBuf = VK_NULL_HANDLE;
    VkDeviceSize streamVOff = 0, streamIOff = 0;
};

template <class T>
class Pool {
public:
    std::uint32_t add(T&& v)
    {
        if (!free_.empty()) {
            const std::uint32_t i = free_.back();
            free_.pop_back();
            items_[i] = std::move(v);
            return i + 1;
        }
        items_.emplace_back(std::move(v));
        return std::uint32_t(items_.size());
    }
    T* get(std::uint32_t h) { return h && h <= items_.size() && items_[h - 1] ? &*items_[h - 1] : nullptr; }
    void remove(std::uint32_t h)
    {
        items_[h - 1].reset();
        free_.push_back(h - 1);
    }
    template <class F> void forEach(F&& f)
    {
        for (auto& i : items_)
            if (i)
                f(*i);
    }
    void clear()
    {
        items_.clear();
        free_.clear();
    }

private:
    std::vector<std::optional<T>> items_;
    std::vector<std::uint32_t> free_;
};

struct RingChunk {
    Buffer buf;
    VkDeviceSize used = 0;
    VkDescriptorSet set0 = VK_NULL_HANDLE;       // frame UBO + real shadow map
    VkDescriptorSet set0Shadow = VK_NULL_HANDLE; // frame UBO + dummy shadow map (shadow pass itself)
};

struct RingAlloc {
    std::uint32_t chunk = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    void* ptr = nullptr;
};

struct FrameSlot {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    std::vector<RingChunk> ring;
    std::vector<VkDescriptorPool> descPools;
    std::uint32_t descPoolCursor = 0;
    using MaterialKey =
        std::tuple<std::uint32_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, bool>;
    std::map<MaterialKey, VkDescriptorSet> set1Cache;
    VkQueryPool queries = VK_NULL_HANDLE;
    PassQueries passQueries;
    std::uint64_t submittedFrame = 0;
    bool submitted = false;
    bool timestamped = false;
    std::vector<std::function<void()>> garbage;
};

constexpr std::uint8_t kPostPipeline = 3;
constexpr std::size_t kShaderModuleCount = 2 * (kPostPipeline + 1);

struct PipelineKey {
    std::uint8_t kind = 0; // 0 scene, 1 shadow, 2 sprite, 3 world composite
    BlendMode blend = BlendMode::Opaque;
    std::uint8_t topology = 0;
    bool instanced = false;
    std::uint32_t pack() const
    {
        return std::uint32_t(kind) | std::uint32_t(blend) << 4 |
               std::uint32_t(instanced) << 8 | std::uint32_t(topology) << 16;
    }
};

struct DrawState {
    VkPipeline pipeline = VK_NULL_HANDLE;
    CullMode cull = CullMode::None;
    bool depthTest = false;
    bool depthWrite = false;
};

struct DrawRec {
    VkBuffer vb = VK_NULL_HANDLE, ib = VK_NULL_HANDLE;
    VkDeviceSize vOff = 0, iOff = 0;
    bool indexed = false;
    std::uint32_t first = 0, count = 0;
    PrimitiveTopology topology = PrimitiveTopology::Triangles;
    DrawItem item; // material/model/sortDepth as submitted
};

struct SpriteBatch {
    TextureHandle texture = 0;
    BlendMode blend = BlendMode::AlphaBlend;
    std::uint32_t firstVertex = 0, vertexCount = 0;
};

class VkRendererImpl final : public IRenderer, private RayShadows, private WorldComposite {
public:
    ~VkRendererImpl() override { shutdown(); }

    bool init(SDL_Window* window, const InitOptions& opts, std::string& error);

    Backend backend() const override { return Backend::Vulkan; }
    const Capabilities& capabilities() const override { return caps_; }
    RayShadows* rayShadows() override { return enableRays_ ? this : nullptr; }
    void buildShadowScene(std::span<const glm::vec3> triangles,
                          std::span<const std::uint32_t> radiance) override;
    WorldComposite* worldComposite() override { return opts_.bloom || opts_.autoExposure ? this : nullptr; }
    void compositeWorld() override;

    TextureHandle createTexture(const TextureDesc& desc) override;
    void updateTexture(TextureHandle h, std::span<const std::uint8_t> rgba) override;
    void updateTextureRows(TextureHandle h, std::span<const std::uint8_t> rgba,
                           std::uint32_t firstRow, std::uint32_t rowCount) override;
    void destroyTexture(TextureHandle h) override;
    MeshHandle createMesh(const MeshDesc& desc) override;
    void updateMesh(MeshHandle h, std::span<const Vertex> vertices, std::span<const std::uint32_t> indices) override;
    void destroyMesh(MeshHandle h) override;

    bool beginFrame(const glm::vec4& clearColor) override;
    void setViewport(const Rect& r) override;
    void setScene(const SceneParams& p) override;
    void draw(const DrawItem& item) override;
    void setCanvas(glm::vec2 canvasSize, const Rect& windowRect) override;
    void sprite(const Sprite& s) override;
    void endFrame(FrameSync sync) override;

    bool readback(std::vector<std::uint8_t>& rgba, int& width, int& height) override;
    void resize(int width, int height) override;
    void setVsync(bool on) override;
    FrameStats stats() const override { return lastStats_; }
    RendererProfile profile() const override;
    bool deviceLost() const override { return lost_; }

private:
    void shutdown();
    void markLost();
    void collectGpuTime(FrameSlot& f, FrameStats& stats, std::uint64_t publicationFrame);
    unsigned beginPassTiming(GpuPass pass);
    void endPassTiming(unsigned first);
    bool createInstance(std::string& error);
    bool pickDevice(std::string& error);
    bool createDevice(std::string& error);
    bool createSwapchain();
    void destroySwapchain();
    bool createTargets(std::uint32_t w, std::uint32_t h);
    void destroyTargets();
    bool createPipelineObjects(std::string& error);
    VkPipeline pipeline(const PipelineKey& key);

    // hostPreferred: extra properties preferred for host-visible buffers (default: device-local, e.g. ReBAR VRAM).
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, Buffer& out,
                      VkMemoryPropertyFlags hostPreferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    void destroyBuffer(Buffer& b);
    bool createImage(std::uint32_t w, std::uint32_t h, std::uint32_t mips, VkFormat fmt, VkImageUsageFlags usage,
                     VkSampleCountFlagBits samples, VkImageAspectFlags aspect, Image& out, const char* name);
    void destroyImage(Image& img);
    void setName(VkObjectType type, std::uint64_t handle, const char* name);
    void immediate(const std::function<void(VkCommandBuffer)>& record);
    void deferDestroy(std::function<void()> fn) { frames_[slot_].garbage.push_back(std::move(fn)); }
    VkSampler sampler(Filter f, Wrap u, Wrap v, bool mips, bool aniso = true);
    bool uploadTexture(Texture& t, std::span<const std::uint8_t> rgba, bool mips);
    void updateTextureRegion(TextureHandle h, Texture& t, std::span<const std::uint8_t> rgba, TextureRows rows);
    void recordTextureStreamUpload(VkCommandBuffer cmd, Texture& t, VkDeviceSize offset, TextureRows rows);
    bool createModule(std::span<const std::uint32_t> code, VkShaderModule& module);
    bool uploadMeshStatic(Mesh& m, std::span<const Vertex> v, std::span<const std::uint32_t> idx);
    bool uploadMeshVersion(Mesh& m, std::span<const Vertex> v, std::span<const std::uint32_t> idx);

    RingAlloc ringAlloc(VkDeviceSize size, VkDeviceSize align);
    VkDescriptorSet allocSet(VkDescriptorSetLayout layout);
    VkDescriptorSet set0For(std::uint32_t chunk, bool shadowPass);
    VkDescriptorSet set1For(std::uint32_t chunk, TextureHandle base, TextureHandle second, TextureHandle env,
                            TextureHandle snowField, TextureHandle powderLight, bool aniso);
    Texture& texOrWhite(TextureHandle h);

    static void barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, VkImageLayout from,
                        VkImageLayout to, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                        VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess, std::uint32_t mips = 1,
                        std::uint32_t baseMip = 0);
    Image& activeColor() { return drawingWorld_ ? world_ : color_; }
    void prepareColor(VkCommandBuffer cmd);
    void prepareWorldTexture(VkCommandBuffer cmd);
    void beginMainRendering(VkAttachmentLoadOp colorLoad);
    void endMainRendering();
    void applyViewport(VkCommandBuffer cmd, const Rect& r, std::uint32_t fbW, std::uint32_t fbH);
    void flush();
    void flushScene();
    void flushSprites();
    void renderShadowMap(RingAlloc frameUbo);
    void recordDraw(VkCommandBuffer cmd, const DrawRec& d, std::uint8_t kind, RingAlloc frameUbo, DrawState& bound);

    SDL_Window* window_ = nullptr;
    InitOptions opts_;
    Capabilities caps_;
    bool vsync_ = true;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    PFN_vkSetDebugUtilsObjectNameEXT setObjectName_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties physProps_{};
    VkDevice device_ = VK_NULL_HANDLE;
    std::uint32_t queueFamily_ = 0;
    VkQueue queue_ = VK_NULL_HANDLE;
    Allocator alloc_;
    std::uint64_t timestampMask_ = 0;
    bool anisotropySupported_ = false;
    bool enableRays_ = false;
    RayScene rayScene_;
    Buffer rayRadiance_;
    bool hasRayRadiance_ = false;
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D swapExtent_{};
    std::vector<VkImage> swapImages_;
    std::vector<VkSemaphore> renderDone_; // one per swapchain image
    bool swapchainDirty_ = false;

    Image color_, msaaColor_, depth_, shadowMap_, dummyShadow_;
    // Render/resolve directly into mip zero until compositeWorld switches to color_.
    Image world_;
    VkImageView worldBase_ = VK_NULL_HANDLE;
    VkSampler worldSampler_ = VK_NULL_HANDLE;
    std::uint32_t worldLevels_ = 0;
    bool drawingWorld_ = false;
    std::uint32_t targetW_ = 0, targetH_ = 0;
    bool haveFrame_ = false; // offscreen target holds a completed frame

    VkCommandPool immPool_ = VK_NULL_HANDLE;
    VkFence immFence_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout set0Layout_ = VK_NULL_HANDLE, set1Layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout_ = VK_NULL_HANDLE;
    VkPipelineCache pipeCache_ = VK_NULL_HANDLE;
    VkShaderModule modules_[kShaderModuleCount]{};
    std::unordered_map<std::uint32_t, VkPipeline> pipelines_;
    std::unordered_map<std::uint32_t, VkSampler> samplers_;
    VkSampler shadowSampler_ = VK_NULL_HANDLE;

    Pool<Texture> textures_;
    std::vector<TextureHandle> pendingTextureUploads_;
    Pool<Mesh> meshes_;
    std::uint64_t textureSerial_ = 0;
    TextureHandle white_ = 0;

    std::array<FrameSlot, kFramesInFlight> frames_{};
    std::uint32_t slot_ = 0;
    std::uint64_t frameNumber_ = 0;
    bool inFrame_ = false;
    bool rendering_ = false;
    bool presentThisFrame_ = false;
    bool lost_ = false; // a fatal device, surface or frame error prevents further rendering
    std::uint32_t imageIndex_ = 0;

    // Current pass state.
    enum class Mode { None, Scene, Canvas } mode_ = Mode::None;
    Rect viewport_{};
    SceneParams scene_;
    std::vector<DrawRec> draws_;
    std::vector<std::uint32_t> order_;
    std::vector<DrawItem> items_; // draws_[i].item, contiguous for the shared shader_interface helpers
    glm::vec2 canvasSize_{800, 600};
    Rect canvasRect_{};
    std::vector<SpriteVertex> spriteVerts_;
    std::vector<SpriteBatch> spriteBatches_;

    FrameStats curStats_, lastStats_;
    RendererProfile profile_;
    bool memoryBudgetSupported_ = false;
    glm::vec4 clearColor_{0.0f};
};

// ----------------------------------------------------------------------------------------------------------
// Init / shutdown

bool VkRendererImpl::createInstance(std::string& error)
{
    // volk: no link-time libvulkan/vulkan-1.dll, so a machine without Vulkan still starts (GL fallback). Same
    // loader SDL opened for this window.
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!gipa) {
        error = std::string("Vulkan loader: ") + SDL_GetError();
        return false;
    }
    volkInitializeCustom(gipa);
    // SDL's offscreen backend has no display to present to. Our hidden
    // windows already render and read back from color_, so they need no
    // VK_EXT_headless_surface. Real windows can be shown after startup.
    const char* driver = SDL_GetCurrentVideoDriver();
    const bool offscreen = driver && std::strcmp(driver, "offscreen") == 0 &&
                           (SDL_GetWindowFlags(window_) & SDL_WINDOW_HIDDEN);
    std::vector<const char*> exts;
    if (!offscreen) {
        Uint32 extCount = 0;
        const char* const* sdlExt = SDL_Vulkan_GetInstanceExtensions(&extCount);
        if (!sdlExt) {
            error = std::string("SDL_Vulkan_GetInstanceExtensions: ") + SDL_GetError();
            return false;
        }
        exts.assign(sdlExt, sdlExt + extCount);
    }
    std::vector<const char*> layers;
    if (opts_.validation) {
        std::uint32_t n = 0;
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        std::vector<VkLayerProperties> lp(n);
        vkEnumerateInstanceLayerProperties(&n, lp.data());
        const bool haveLayer = std::ranges::any_of(
            lp, [](const VkLayerProperties& p) { return std::strcmp(p.layerName, "VK_LAYER_KHRONOS_validation") == 0; });
        if (haveLayer)
            layers.push_back("VK_LAYER_KHRONOS_validation");
        else
            std::fprintf(stderr, "[vulkan] validation requested but VK_LAYER_KHRONOS_validation is missing\n");
    }
    // Debug utils for object names and (with validation) the messenger.
    std::uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> ep(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, ep.data());
    const bool haveDebugUtils = std::ranges::any_of(
        ep, [](const VkExtensionProperties& p) { return std::strcmp(p.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0; });
    if (haveDebugUtils)
        exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Hot Rod: American Street Drag";
    app.pEngineName = "hotrod_native";
    app.apiVersion = VK_API_VERSION_1_3;

    VkDebugUtilsMessengerCreateInfoEXT dbg{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    dbg.pfnUserCallback = debugCallback;

    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = std::uint32_t(exts.size());
    ci.ppEnabledExtensionNames = exts.data();
    ci.enabledLayerCount = std::uint32_t(layers.size());
    ci.ppEnabledLayerNames = layers.data();
    if (haveDebugUtils && !layers.empty())
        ci.pNext = &dbg; // also covers instance creation/destruction
    if (VkResult r = vkCreateInstance(&ci, nullptr, &instance_); r != VK_SUCCESS) {
        error = "vkCreateInstance failed (" + std::to_string(int(r)) + ")";
        return false;
    }
    volkLoadInstance(instance_);
    if (haveDebugUtils) {
        setObjectName_ = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(
            vkGetInstanceProcAddr(instance_, "vkSetDebugUtilsObjectNameEXT"));
        if (!layers.empty()) {
            auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
            if (create)
                create(instance_, &dbg, nullptr, &messenger_);
        }
    }
    if (!offscreen && !SDL_Vulkan_CreateSurface(window_, instance_, nullptr, &surface_)) {
        error = std::string("SDL_Vulkan_CreateSurface: ") + SDL_GetError();
        return false;
    }
    return true;
}

constexpr const char* rayExtensions[] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                         VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                         VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};

bool supportsExtensions(VkPhysicalDevice device, std::span<const char* const> names)
{
    std::uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS)
        return false;
    std::vector<VkExtensionProperties> extensions(count);
    if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions.data()) != VK_SUCCESS)
        return false;
    for (const char* name : names) {
        if (std::ranges::none_of(extensions, [&](const auto& e) { return std::strcmp(name, e.extensionName) == 0; }))
            return false;
    }
    return true;
}

bool supportsRayShadows(VkPhysicalDevice device)
{
    if (!supportsExtensions(device, rayExtensions))
        return false;

    VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
    VkPhysicalDeviceBufferDeviceAddressFeatures address{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
                                                         &acceleration};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &address};
    vkGetPhysicalDeviceFeatures2(device, &features);
    return query.rayQuery && acceleration.accelerationStructure && address.bufferDeviceAddress;
}

bool VkRendererImpl::pickDevice(std::string& error)
{
    std::uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance_, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(instance_, &n, devs.data());
    int bestScore = -1;
    for (VkPhysicalDevice d : devs) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.apiVersion < VK_API_VERSION_1_3)
            continue;
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &f13;
        vkGetPhysicalDeviceFeatures2(d, &f2);
        if (!f13.dynamicRendering || !f13.synchronization2)
            continue;
        std::uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qp(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, qp.data());
        const bool rayQueries = opts_.rayShadows && supportsRayShadows(d);
        for (std::uint32_t q = 0; q < qn; ++q) {
            if (!(qp[q].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                continue;
            if (surface_) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(d, q, surface_, &present);
                if (!present) continue;
            }
            // Prefer a combined queue for AS builds, never select a software
            // implementation over a hardware device just to get ray queries.
            const bool canTrace = rayQueries && (qp[q].queueFlags & VK_QUEUE_COMPUTE_BIT);
            const int rank = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                             : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                                      : 1;
            const int score = rank * 2 + canTrace;
            if (score > bestScore) {
                bestScore = score;
                enableRays_ = canTrace;
                phys_ = d;
                queueFamily_ = q;
                const auto bits = qp[q].timestampValidBits;
                timestampMask_ = bits && p.limits.timestampComputeAndGraphics ? UINT64_MAX >> (64 - bits) : 0;
            }
            if (!rayQueries || canTrace) break;
        }
    }
    if (!phys_) {
        error = "no Vulkan 1.3 graphics device with dynamicRendering+synchronization2";
        if (surface_) error += " and presentation support";
        return false;
    }
    vkGetPhysicalDeviceProperties(phys_, &physProps_);
    return true;
}

RendererProfile VkRendererImpl::profile() const
{
    RendererProfile result = profile_;
    if (!memoryBudgetSupported_ || lost_)
        return result;

    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &budget};
    vkGetPhysicalDeviceMemoryProperties2(phys_, &props);
    result.deviceHeapUsageBytes = 0;
    result.deviceHeapBudgetBytes = 0;
    for (std::uint32_t i = 0; i < props.memoryProperties.memoryHeapCount; ++i) {
        if (props.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            result.deviceHeapUsageBytes += static_cast<std::int64_t>(budget.heapUsage[i]);
            result.deviceHeapBudgetBytes += static_cast<std::int64_t>(budget.heapBudget[i]);
        }
    }
    return result;
}

bool VkRendererImpl::createDevice(std::string& error)
{
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(phys_, &supported);
    anisotropySupported_ = supported.samplerAnisotropy;

    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = queueFamily_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    f13.shaderDemoteToHelperInvocation = VK_TRUE; // glslc lowers `discard` to demote (core 1.3, mandatory)
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.pNext = &f13;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &f12;
    f2.features.samplerAnisotropy = anisotropySupported_;

    VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
    profile_.pipelineCacheHits = 0;
    constexpr const char* budgetExtension[] = {VK_EXT_MEMORY_BUDGET_EXTENSION_NAME};
    memoryBudgetSupported_ = supportsExtensions(phys_, budgetExtension);
    const char* exts[2 + std::size(rayExtensions)];
    std::uint32_t extensionCount = 0;
    if (surface_) exts[extensionCount++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    if (enableRays_) {
        std::ranges::copy(rayExtensions, exts + extensionCount);
        extensionCount += std::size(rayExtensions);
        f12.bufferDeviceAddress = VK_TRUE;
        f13.pNext = &acceleration;
        acceleration.accelerationStructure = VK_TRUE;
        query.rayQuery = VK_TRUE;
    }
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    ci.pNext = &f2;
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &qci;
    ci.enabledExtensionCount = extensionCount;
    if (memoryBudgetSupported_)
        exts[ci.enabledExtensionCount++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
    ci.ppEnabledExtensionNames = exts;
    if (VkResult r = vkCreateDevice(phys_, &ci, nullptr, &device_); r != VK_SUCCESS) {
        error = "vkCreateDevice failed (" + std::to_string(int(r)) + ")";
        return false;
    }
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    alloc_.init(phys_, device_);

    caps_.deviceName = physProps_.deviceName;
    const std::uint32_t dv = physProps_.driverVersion;
    caps_.driverVersion = std::to_string(VK_API_VERSION_MAJOR(dv)) + "." + std::to_string(VK_API_VERSION_MINOR(dv)) +
                          "." + std::to_string(VK_API_VERSION_PATCH(dv));
    caps_.maxTextureSize = physProps_.limits.maxImageDimension2D;
    caps_.maxAnisotropy = anisotropySupported_ ? physProps_.limits.maxSamplerAnisotropy : 1.0f;

    const VkSampleCountFlags counts =
        physProps_.limits.framebufferColorSampleCounts & physProps_.limits.framebufferDepthSampleCounts;
    for (int s = std::clamp(opts_.msaaSamples, 1, 64); s > 1; s /= 2)
        if (counts & VkSampleCountFlags(s)) {
            samples_ = VkSampleCountFlagBits(s);
            break;
        }
    return true;
}

bool VkRendererImpl::init(SDL_Window* window, const InitOptions& opts, std::string& error)
{
    window_ = window;
    opts_ = opts;
    vsync_ = opts.vsync;
    if (!createInstance(error) || !pickDevice(error) || !createDevice(error))
        return false;

    for (auto& f : frames_) {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex = queueFamily_;
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        vkCreateCommandPool(device_, &pci, nullptr, &f.pool);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        vkAllocateCommandBuffers(device_, &ai, &f.cmd);
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(device_, &fci, nullptr, &f.fence);
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(device_, &sci, nullptr, &f.acquired);
        if (timestampMask_) {
            VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qci.queryCount = opts_.profilePasses ? PassQueries::maxQueries : 2;
            if (vkCreateQueryPool(device_, &qci, nullptr, &f.queries) != VK_SUCCESS)
                f.queries = VK_NULL_HANDLE;
        }
    }
    {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex = queueFamily_;
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateCommandPool(device_, &pci, nullptr, &immPool_) != VK_SUCCESS ||
            vkCreateFence(device_, &fci, nullptr, &immFence_) != VK_SUCCESS) {
            error = "Cannot create Vulkan upload pool or fence";
            return false;
        }
    }

    if (!createPipelineObjects(error))
        return false;

    // Shadow map (fixed size) + 1x1 dummy bound while the shadow map itself is being rendered.
    const VkImageUsageFlags shadowUsage =
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!createImage(kShadowMapSize, kShadowMapSize, 1, kDepthFormat, shadowUsage, VK_SAMPLE_COUNT_1_BIT,
                     VK_IMAGE_ASPECT_DEPTH_BIT, shadowMap_, "shadowMap") ||
        !createImage(1, 1, 1, kDepthFormat, shadowUsage, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_DEPTH_BIT,
                     dummyShadow_, "dummyShadow")) {
        error = "failed to allocate shadow map";
        return false;
    }
    immediate([&](VkCommandBuffer cmd) {
        // Shadow map starts cleared to 1.0 (fully lit) so a scene with shadows on but no casters is unaffected.
        for (Image* img : {&shadowMap_, &dummyShadow_}) {
            barrier(cmd, img->image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkClearDepthStencilValue cv{1.0f, 0};
            VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            vkCmdClearDepthStencilImage(cmd, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &range);
            barrier(cmd, img->image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            img->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    });

    const std::uint8_t whitePx[4] = {255, 255, 255, 255};
    TextureDesc wd;
    wd.width = wd.height = 1;
    wd.pixels = whitePx;
    wd.generateMips = false;
    wd.filter = Filter::Nearest;
    wd.debugName = "white";
    white_ = createTexture(wd);
    if (!white_) {
        error = "failed to create white texture";
        return false;
    }

    if (surface_ && !createSwapchain()) {
        error = "failed to create swapchain";
        return false;
    }
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (!createTargets(std::uint32_t(std::max(w, 1)), std::uint32_t(std::max(h, 1)))) {
        error = "failed to create render targets";
        return false;
    }
    return true;
}

void VkRendererImpl::shutdown()
{
    if (!device_) {
        if (surface_)
            vkDestroySurfaceKHR(instance_, surface_, nullptr);
        if (instance_)
            vkDestroyInstance(instance_, nullptr);
        surface_ = VK_NULL_HANDLE;
        instance_ = VK_NULL_HANDLE;
        return;
    }
    vkDeviceWaitIdle(device_);
    for (auto& f : frames_) {
        for (auto& g : f.garbage)
            g();
        f.garbage.clear();
        for (auto& c : f.ring)
            destroyBuffer(c.buf);
        for (auto p : f.descPools)
            vkDestroyDescriptorPool(device_, p, nullptr);
        if (f.queries)
            vkDestroyQueryPool(device_, f.queries, nullptr);
        vkDestroySemaphore(device_, f.acquired, nullptr);
        vkDestroyFence(device_, f.fence, nullptr);
        vkDestroyCommandPool(device_, f.pool, nullptr);
    }
    rayScene_.reset();
    destroyBuffer(rayRadiance_);
    textures_.forEach([&](Texture& t) {
        if (t.stream)
            destroyBuffer(t.stream->staging);
        destroyImage(t.img);
    });
    pendingTextureUploads_.clear();
    textures_.clear();
    meshes_.forEach([&](Mesh& m) {
        destroyBuffer(m.vb);
        destroyBuffer(m.ib);
        for (auto& version : m.versions)
            destroyBuffer(version.data);
    });
    meshes_.clear();
    destroyTargets();
    destroyImage(shadowMap_);
    destroyImage(dummyShadow_);
    destroySwapchain();
    for (auto& [k, p] : pipelines_)
        vkDestroyPipeline(device_, p, nullptr);
    for (auto& [k, s] : samplers_)
        vkDestroySampler(device_, s, nullptr);
    if (shadowSampler_)
        vkDestroySampler(device_, shadowSampler_, nullptr);
    for (auto m : modules_)
        if (m)
            vkDestroyShaderModule(device_, m, nullptr);
    vkDestroyPipelineCache(device_, pipeCache_, nullptr);
    vkDestroyPipelineLayout(device_, pipeLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, set0Layout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, set1Layout_, nullptr);
    vkDestroyFence(device_, immFence_, nullptr);
    vkDestroyCommandPool(device_, immPool_, nullptr);
    alloc_.shutdown();
    vkDestroyDevice(device_, nullptr);
    device_ = VK_NULL_HANDLE;
    if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    if (messenger_) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy)
            destroy(instance_, messenger_, nullptr);
    }
    vkDestroyInstance(instance_, nullptr);
    surface_ = VK_NULL_HANDLE;
    instance_ = VK_NULL_HANDLE;
}

// ----------------------------------------------------------------------------------------------------------
// Swapchain and render targets

bool VkRendererImpl::createSwapchain()
{
    VkSurfaceCapabilitiesKHR sc;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &sc) != VK_SUCCESS)
        return false;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    VkExtent2D extent = sc.currentExtent;
    if (extent.width == 0xFFFFFFFFu) {
        extent.width = std::clamp(std::uint32_t(std::max(w, 1)), sc.minImageExtent.width, sc.maxImageExtent.width);
        extent.height = std::clamp(std::uint32_t(std::max(h, 1)), sc.minImageExtent.height, sc.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0)
        return true; // minimised: keep the old (or no) swapchain, retry later

    std::uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, formats.data());
    VkSurfaceFormatKHR fmt = formats.empty() ? VkSurfaceFormatKHR{} : formats[0];
    // UNORM: colour values are written verbatim like the original D3D8 game (no sRGB encode on blit).
    for (const auto& f : formats)
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            fmt = f;
            break;
        }

    vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &n, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_) {
        for (VkPresentModeKHR want : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
            if (std::ranges::find(modes, want) != modes.end()) {
                mode = want;
                break;
            }
    }

    std::uint32_t imageCount = std::max(sc.minImageCount + 1, 3u);
    if (sc.maxImageCount)
        imageCount = std::min(imageCount, sc.maxImageCount);

    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = imageCount;
    ci.imageFormat = fmt.format;
    ci.imageColorSpace = fmt.colorSpace;
    ci.imageExtent = extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = (sc.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                          ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                          : sc.currentTransform;
    ci.compositeAlpha = (sc.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                            : VkCompositeAlphaFlagBitsKHR(sc.supportedCompositeAlpha & -sc.supportedCompositeAlpha);
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swapchain_;
    VkSwapchainKHR sw = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(device_, &ci, nullptr, &sw) != VK_SUCCESS)
        return false;
    destroySwapchain();
    swapchain_ = sw;
    swapFormat_ = fmt.format;
    swapExtent_ = extent;
    vkGetSwapchainImagesKHR(device_, swapchain_, &n, nullptr);
    swapImages_.resize(n);
    vkGetSwapchainImagesKHR(device_, swapchain_, &n, swapImages_.data());
    renderDone_.resize(n);
    for (auto& s : renderDone_) {
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(device_, &sci, nullptr, &s);
    }
    swapchainDirty_ = false;
    return true;
}

void VkRendererImpl::destroySwapchain()
{
    if (!swapchain_)
        return;
    vkDeviceWaitIdle(device_);
    for (auto s : renderDone_)
        vkDestroySemaphore(device_, s, nullptr);
    renderDone_.clear();
    swapImages_.clear();
    vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

bool VkRendererImpl::createTargets(std::uint32_t w, std::uint32_t h)
{
    destroyTargets();
    targetW_ = w;
    targetH_ = h;
    haveFrame_ = false;
    const VkImageUsageFlags colorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!createImage(w, h, 1, kColorFormat, colorUsage, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_COLOR_BIT, color_,
                     "colorTarget") ||
        !createImage(w, h, 1, kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, samples_,
                     VK_IMAGE_ASPECT_DEPTH_BIT, depth_, "depthTarget"))
        return false;
    if (samples_ != VK_SAMPLE_COUNT_1_BIT &&
        !createImage(w, h, 1, kColorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, samples_, VK_IMAGE_ASPECT_COLOR_BIT,
                     msaaColor_, "msaaColor"))
        return false;
    if (worldComposite()) {
        worldLevels_ = std::uint32_t(std::bit_width(std::max(w, h)));
        if (!opts_.autoExposure)
            worldLevels_ = std::min(worldLevels_, 5u); // bloom samples through level four
        if (!createImage(w, h, worldLevels_, kColorFormat,
                         colorUsage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_COLOR_BIT, world_, "worldColor"))
            return false;
        // The attachment must name a single level; the descriptor uses the full view.
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = world_.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = kColorFormat;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device_, &vi, nullptr, &worldBase_) != VK_SUCCESS)
            return false;
    }
    return true;
}

void VkRendererImpl::destroyTargets()
{
    if (color_.image || depth_.image)
        vkDeviceWaitIdle(device_);
    destroyImage(color_);
    destroyImage(depth_);
    destroyImage(msaaColor_);
    if (worldBase_)
        vkDestroyImageView(device_, worldBase_, nullptr);
    worldBase_ = VK_NULL_HANDLE;
    destroyImage(world_);
}

// ----------------------------------------------------------------------------------------------------------
// Resource helpers

void VkRendererImpl::setName(VkObjectType type, std::uint64_t handle, const char* name)
{
    if (!setObjectName_ || !name || !*name)
        return;
    VkDebugUtilsObjectNameInfoEXT ni{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    ni.objectType = type;
    ni.objectHandle = handle;
    ni.pObjectName = name;
    setObjectName_(device_, &ni);
}

bool VkRendererImpl::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, Buffer& out,
                                  VkMemoryPropertyFlags hostPreferred)
{
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = std::max<VkDeviceSize>(size, 4);
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &ci, nullptr, &out.buffer) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device_, out.buffer, &req);
    const bool ok =
        hostVisible ? alloc_.allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                      hostPreferred, true, out.mem)
                    : alloc_.allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, true, out.mem);
    if (!ok || vkBindBufferMemory(device_, out.buffer, out.mem.memory, out.mem.offset) != VK_SUCCESS) {
        alloc_.free(out.mem);
        vkDestroyBuffer(device_, out.buffer, nullptr);
        out = Buffer{};
        return false;
    }
    out.size = ci.size;
    return true;
}

void VkRendererImpl::destroyBuffer(Buffer& b)
{
    if (b.buffer)
        vkDestroyBuffer(device_, b.buffer, nullptr);
    alloc_.free(b.mem);
    b = Buffer{};
}

bool VkRendererImpl::createImage(std::uint32_t w, std::uint32_t h, std::uint32_t mips, VkFormat fmt,
                                 VkImageUsageFlags usage, VkSampleCountFlagBits samples, VkImageAspectFlags aspect,
                                 Image& out, const char* name)
{
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {w, h, 1};
    ci.mipLevels = mips;
    ci.arrayLayers = 1;
    ci.samples = samples;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ci, nullptr, &out.image) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device_, out.image, &req);
    if (!alloc_.allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, false, out.mem) ||
        vkBindImageMemory(device_, out.image, out.mem.memory, out.mem.offset) != VK_SUCCESS) {
        destroyImage(out);
        return false;
    }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = {aspect, 0, mips, 0, 1};
    if (vkCreateImageView(device_, &vi, nullptr, &out.view) != VK_SUCCESS) {
        destroyImage(out);
        return false;
    }
    out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    setName(VK_OBJECT_TYPE_IMAGE, std::uint64_t(out.image), name);
    return true;
}

void VkRendererImpl::destroyImage(Image& img)
{
    if (img.view)
        vkDestroyImageView(device_, img.view, nullptr);
    if (img.image)
        vkDestroyImage(device_, img.image, nullptr);
    alloc_.free(img.mem);
    img = Image{};
}

void VkRendererImpl::immediate(const std::function<void(VkCommandBuffer)>& record)
{
    const auto check = [&](VkResult result, const char* operation) {
        if (result == VK_SUCCESS) return;
        if (result == VK_ERROR_DEVICE_LOST) markLost();
        throw std::runtime_error(std::string(operation) + " failed during Vulkan upload (" +
                                 std::to_string(result) + ")");
    };
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = immPool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    check(vkAllocateCommandBuffers(device_, &ai, &cmd), "vkAllocateCommandBuffers");
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");
    record(cmd);
    check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cbi.commandBuffer = cmd;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    check(vkQueueSubmit2(queue_, 1, &si, immFence_), "vkQueueSubmit2");
    const auto waited = vkWaitForFences(device_, 1, &immFence_, VK_TRUE, UINT64_MAX);
    if (waited != VK_SUCCESS && waited != VK_ERROR_DEVICE_LOST)
        check(vkDeviceWaitIdle(device_), "vkDeviceWaitIdle");
    check(waited, "vkWaitForFences");
    check(vkResetFences(device_, 1, &immFence_), "vkResetFences");
    vkFreeCommandBuffers(device_, immPool_, 1, &cmd);
}

void VkRendererImpl::barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, VkImageLayout from,
                             VkImageLayout to, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess, std::uint32_t mips,
                             std::uint32_t baseMip)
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

VkSampler VkRendererImpl::sampler(Filter f, Wrap u, Wrap v, bool mips, bool aniso)
{
    const std::uint32_t key = std::uint32_t(f) | std::uint32_t(u) << 4 | std::uint32_t(v) << 8 | std::uint32_t(mips) << 12 |
                              std::uint32_t(aniso) << 13;
    if (auto it = samplers_.find(key); it != samplers_.end())
        return it->second;
    auto addr = [](Wrap w) {
        return w == Wrap::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT
               : w == Wrap::Clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                                  : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    };
    VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    // Nearest and Linear use level zero. Only Trilinear blends levels and uses anisotropy.
    const bool tri = f == Filter::Trilinear && mips;
    ci.magFilter = f == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    ci.minFilter = ci.magFilter;
    ci.mipmapMode = tri ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = addr(u);
    ci.addressModeV = addr(v);
    ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    ci.minLod = 0.0f;
    ci.maxLod = mips && (tri || f == Filter::BilinearMip) ? VK_LOD_CLAMP_NONE : 0.0f;
    const float maxAniso = std::min(opts_.anisotropy, caps_.maxAnisotropy);
    ci.anisotropyEnable = aniso && tri && anisotropySupported_ && maxAniso > 1.0f;
    ci.maxAnisotropy = ci.anisotropyEnable ? maxAniso : 1.0f;
    VkSampler s = VK_NULL_HANDLE;
    vkCreateSampler(device_, &ci, nullptr, &s);
    samplers_[key] = s;
    return s;
}

// ----------------------------------------------------------------------------------------------------------
// Textures

bool VkRendererImpl::uploadTexture(Texture& t, std::span<const std::uint8_t> rgba, bool mips)
{
    std::vector<std::vector<std::uint8_t>> chain;
    if (mips)
        chain = buildMipChain(t.width, t.height, rgba, t.mipRounding);
    VkDeviceSize total = rgba.size();
    for (const auto& c : chain)
        total += c.size();
    Buffer staging;
    if (!createBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging))
        return false;
    std::vector<VkBufferImageCopy> copies;
    VkDeviceSize off = 0;
    std::uint32_t w = t.width, h = t.height;
    for (std::uint32_t level = 0; level < t.mips; ++level) {
        const auto src = level == 0 ? rgba : std::span<const std::uint8_t>(chain[level - 1]);
        std::memcpy(static_cast<char*>(staging.mem.mapped) + off, src.data(), src.size());
        VkBufferImageCopy c{};
        c.bufferOffset = off;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        c.imageExtent = {w, h, 1};
        copies.push_back(c);
        off += src.size();
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    immediate([&](VkCommandBuffer cmd) {
        // Previous submissions on the queue may still sample the old contents (WAR): ALL_COMMANDS covers them.
        barrier(cmd, t.img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, t.mips);
        vkCmdCopyBufferToImage(cmd, staging.buffer, t.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               std::uint32_t(copies.size()), copies.data());
        barrier(cmd, t.img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                kMaterialTextureStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, t.mips);
    });
    t.img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    destroyBuffer(staging);
    profile_.textureUploadBytes += total;
    return true;
}

void VkRendererImpl::recordTextureStreamUpload(VkCommandBuffer cmd, Texture& t, VkDeviceSize offset, TextureRows rows)
{
    // The image is shared between frame slots. Order the overwrite after prior copies and V/F sampling.
    const bool initialized = t.img.layout != VK_IMAGE_LAYOUT_UNDEFINED;
    barrier(cmd, t.img.image, VK_IMAGE_ASPECT_COLOR_BIT, t.img.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            initialized ? kMaterialTextureStages | VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_NONE,
            initialized ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT : VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset.y = static_cast<std::int32_t>(rows.first);
    copy.imageExtent = {t.width, rows.count(), 1};
    vkCmdCopyBufferToImage(cmd, t.stream->staging.buffer, t.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier(cmd, t.img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            kMaterialTextureStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    t.img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    profile_.textureUploadBytes += t.rowBytes() * rows.count();
}

TextureHandle VkRendererImpl::createTexture(const TextureDesc& desc)
{
    if (!desc.width || !desc.height || desc.pixels.size() < std::size_t(desc.width) * desc.height * 4 ||
        desc.width > caps_.maxTextureSize || desc.height > caps_.maxTextureSize)
        return 0;
    Texture t;
    t.width = desc.width;
    t.height = desc.height;
    t.mipRounding = desc.mipRounding;
    t.mips = desc.generateMips ? std::uint32_t(std::bit_width(std::max(desc.width, desc.height))) : 1;
    if (!createImage(t.width, t.height, t.mips, kColorFormat,
                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SAMPLE_COUNT_1_BIT,
                     VK_IMAGE_ASPECT_COLOR_BIT, t.img, desc.debugName.c_str()))
        return 0;
    t.sampler = sampler(desc.filter, desc.wrapU, desc.wrapV, t.mips > 1);
    t.isoSampler = sampler(desc.filter, desc.wrapU, desc.wrapV, t.mips > 1, false);
    t.serial = ++textureSerial_;
    if (desc.streaming && t.mips == 1) {
        t.stream = std::make_unique<TextureStream>();
        if (!createBuffer(VkDeviceSize(t.byteSize()) * kTextureStagingSlices, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true,
                          t.stream->staging, 0)) {
            destroyImage(t.img);
            return 0;
        }
        std::memcpy(t.stream->staging.mem.mapped, desc.pixels.data(), t.byteSize());
        immediate([&](VkCommandBuffer cmd) { recordTextureStreamUpload(cmd, t, 0, {0, t.height}); });
    } else if (!uploadTexture(t, desc.pixels.first(t.byteSize()), t.mips > 1)) {
        destroyImage(t.img);
        return 0;
    }
    ++profile_.textureCreates;
    return textures_.add(std::move(t));
}

void VkRendererImpl::updateTexture(TextureHandle h, std::span<const std::uint8_t> rgba)
{
    if (Texture* t = textures_.get(h))
        updateTextureRegion(h, *t, rgba, {0, t->height});
}

void VkRendererImpl::updateTextureRows(TextureHandle h, std::span<const std::uint8_t> rgba,
                                       std::uint32_t firstRow, std::uint32_t rowCount)
{
    Texture* t = textures_.get(h);
    if (!t || !rowCount || firstRow >= t->height || rowCount > t->height - firstRow)
        return;
    updateTextureRegion(h, *t, rgba, {firstRow, firstRow + rowCount});
}

void VkRendererImpl::updateTextureRegion(TextureHandle h, Texture& t, std::span<const std::uint8_t> rgba,
                                         TextureRows rows)
{
    if (lost_ || rgba.size() < t.byteSize())
        return;
    if (!t.stream) {
        uploadTexture(t, rgba.first(t.byteSize()), t.mips > 1);
        return;
    }

    TextureStream& stream = *t.stream;
    if (stream.pendingRows.count()) {
        // Refresh the whole union (including any gap) from the latest complete image.
        rows.first = std::min(rows.first, stream.pendingRows.first);
        rows.end = std::max(rows.end, stream.pendingRows.end);
    } else {
        pendingTextureUploads_.push_back(h);
    }
    // The extra slice keeps in-frame updates off the slice already recorded for this frame.
    // Pack the interval at the slice start; each RGBA8 slice offset is already texel-aligned.
    const auto offset = t.stagingOffset(frameNumber_ + inFrame_);
    const auto rowBytes = t.rowBytes();
    std::memcpy(static_cast<std::uint8_t*>(stream.staging.mem.mapped) + offset,
                rgba.data() + rowBytes * rows.first, rowBytes * rows.count());
    stream.pendingRows = rows;
}

void VkRendererImpl::destroyTexture(TextureHandle h)
{
    Texture* t = textures_.get(h);
    if (!t || h == white_)
        return;
    Image img = t->img;
    if (t->stream) {
        if (t->stream->pendingRows.count())
            std::erase(pendingTextureUploads_, h);
        deferDestroy([this, img, staging = t->stream->staging]() mutable {
            destroyBuffer(staging);
            destroyImage(img);
        });
    } else {
        deferDestroy([this, img]() mutable { destroyImage(img); });
    }
    textures_.remove(h);
}

Texture& VkRendererImpl::texOrWhite(TextureHandle h)
{
    Texture* t = textures_.get(h);
    return t ? *t : *textures_.get(white_);
}

// ----------------------------------------------------------------------------------------------------------
// Meshes

bool VkRendererImpl::uploadMeshStatic(Mesh& m, std::span<const Vertex> v, std::span<const std::uint32_t> idx)
{
    const VkDeviceSize vSize = v.size_bytes(), iSize = idx.size_bytes();
    if (!createBuffer(vSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, m.vb))
        return false;
    if (iSize && !createBuffer(iSize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, m.ib))
        return false;
    Buffer staging;
    if (!createBuffer(vSize + iSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging))
        return false;
    std::memcpy(staging.mem.mapped, v.data(), vSize);
    if (iSize)
        std::memcpy(static_cast<char*>(staging.mem.mapped) + vSize, idx.data(), iSize);
    immediate([&](VkCommandBuffer cmd) {
        VkBufferCopy c{0, 0, vSize};
        if (vSize)
            vkCmdCopyBuffer(cmd, staging.buffer, m.vb.buffer, 1, &c);
        if (iSize) {
            c = {vSize, 0, iSize};
            vkCmdCopyBuffer(cmd, staging.buffer, m.ib.buffer, 1, &c);
        }
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
        mb.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    });
    destroyBuffer(staging);
    return true;
}

bool VkRendererImpl::uploadMeshVersion(Mesh& m, std::span<const Vertex> v, std::span<const std::uint32_t> idx)
{
    // beginFrame waits for the slot fence. Before then, even the slot
    // matching frameNumber_ may still be executing on the device.
    auto& versions = m.versions;
    auto next = std::find_if(versions.begin(), versions.end(), [&](const MeshVersion& slot) {
        return !slot.reusableFrame || (inFrame_ && slot.reusableFrame <= frameNumber_);
    });
    const auto bytes = v.size_bytes() + idx.size_bytes();
    if (next == versions.end() || next->data.size < bytes) {
        Buffer fresh;
        const auto capacity = (bytes + 65535) & ~VkDeviceSize(65535);
        VkBufferUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        if (!m.fixedIndices)
            usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        if (!createBuffer(capacity, usage, true, fresh))
            return false;
        if (next != versions.end()) {
            destroyBuffer(next->data);
        } else if (versions.size() < kFramesInFlight) {
            versions.emplace_back();
            next = versions.end() - 1;
        } else {
            // Multiple updates after drawing in the same frame: preserve
            // the bytes already referenced by queued draws until retirement.
            next = versions.end() - 1;
            deferDestroy([this, old = next->data]() mutable { destroyBuffer(old); });
        }
        next->data = fresh;
    }
    next->reusableFrame = 0;
    auto* dst = static_cast<char*>(next->data.mem.mapped);
    std::memcpy(dst, v.data(), v.size_bytes());
    if (!idx.empty())
        std::memcpy(dst + v.size_bytes(), idx.data(), idx.size_bytes());
    std::iter_swap(versions.begin(), next);
    return true;
}

MeshHandle VkRendererImpl::createMesh(const MeshDesc& desc)
{
    if (desc.fixedIndices && (!desc.dynamic || !desc.retainUpdates || desc.indices.empty()))
        throw std::invalid_argument("Fixed Vulkan mesh indices require a retained dynamic mesh with indices");
    if (desc.vertices.empty())
        return 0;
    Mesh m;
    m.vertexCount = std::uint32_t(desc.vertices.size());
    m.indexCount = std::uint32_t(desc.indices.size());
    m.topology = desc.topology;
    m.dynamic = desc.dynamic;
    m.fixedIndices = desc.fixedIndices;
    if (m.fixedIndices) {
        // Coherent mapped memory makes the single index copy visible at queue
        // submission, just like retained vertices, without an immediate upload.
        if (!createBuffer(desc.indices.size_bytes(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true, m.ib))
            return 0;
        if (!uploadMeshVersion(m, desc.vertices, {})) {
            destroyBuffer(m.ib);
            return 0;
        }
        std::memcpy(m.ib.mem.mapped, desc.indices.data(), desc.indices.size_bytes());
    } else if (m.dynamic && desc.retainUpdates) {
        if (!uploadMeshVersion(m, desc.vertices, desc.indices))
            return 0;
    } else if (m.dynamic) {
        m.cpuVertices.assign(desc.vertices.begin(), desc.vertices.end());
        m.cpuIndices.assign(desc.indices.begin(), desc.indices.end());
    } else if (!uploadMeshStatic(m, desc.vertices, desc.indices)) {
        destroyBuffer(m.vb);
        destroyBuffer(m.ib);
        return 0;
    }
    ++profile_.meshCreates;
    profile_.meshUploadBytes += desc.vertices.size_bytes() + desc.indices.size_bytes();
    return meshes_.add(std::move(m));
}

void VkRendererImpl::updateMesh(MeshHandle h, std::span<const Vertex> vertices, std::span<const std::uint32_t> indices)
{
    Mesh* m = meshes_.get(h);
    if (!m)
        return;
    if (m->fixedIndices && !indices.empty())
        throw std::invalid_argument("Cannot replace fixed Vulkan mesh indices");
    if (vertices.empty())
        return;
    const bool retained = !m->versions.empty();
    if (retained && !uploadMeshVersion(*m, vertices, indices))
        throw std::runtime_error("Cannot update retained Vulkan mesh");
    m->vertexCount = std::uint32_t(vertices.size());
    if (!m->fixedIndices)
        m->indexCount = std::uint32_t(indices.size());
    if (!retained) {
        if (m->dynamic) {
            m->cpuVertices.assign(vertices.begin(), vertices.end());
            m->cpuIndices.assign(indices.begin(), indices.end());
            m->streamedFrame = ~0ull;
        } else {
            Buffer vb = m->vb, ib = m->ib;
            deferDestroy([this, vb, ib]() mutable {
                destroyBuffer(vb);
                destroyBuffer(ib);
            });
            m->vb = m->ib = Buffer{};
            if (!uploadMeshStatic(*m, vertices, indices))
                return;
        }
    }
    profile_.meshUploadBytes += vertices.size_bytes() + indices.size_bytes();
}

void VkRendererImpl::destroyMesh(MeshHandle h)
{
    Mesh* m = meshes_.get(h);
    if (!m)
        return;
    for (const auto& version : m->versions)
        deferDestroy([this, old = version.data]() mutable { destroyBuffer(old); });
    Buffer vb = m->vb, ib = m->ib;
    deferDestroy([this, vb, ib]() mutable {
        destroyBuffer(vb);
        destroyBuffer(ib);
    });
    meshes_.remove(h);
}

// ----------------------------------------------------------------------------------------------------------
// Pipelines and descriptors

bool VkRendererImpl::createModule(std::span<const std::uint32_t> code, VkShaderModule& module)
{
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = code.size_bytes();
    ci.pCode = code.data();
    const auto start = std::chrono::steady_clock::now();
    if (vkCreateShaderModule(device_, &ci, nullptr, &module) != VK_SUCCESS)
        return false;
    profile_.shaderBuildMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ++profile_.shaderBuilds;
    return true;
}

void VkRendererImpl::buildShadowScene(std::span<const glm::vec3> triangles,
                                      std::span<const std::uint32_t> radiance)
{
    if (rayScene_.handle() || inFrame_ || frameNumber_)
        throw std::logic_error("Static ray shadows must be built once before rendering");
    if (!radiance.empty() && radiance.size() != triangles.size() / 3)
        throw std::invalid_argument("Ray scene: expected one radiance value per triangle");
    if (radiance.size_bytes() > physProps_.limits.maxStorageBufferRange)
        throw std::runtime_error("Ray scene: radiance exceeds storage buffer range");
    rayScene_.build(phys_, device_, triangles, [this](const auto& record) { immediate(record); });

    // The ray shader statically uses binding 3. For visibility-only queries createBuffer's
    // four-byte minimum keeps it valid; setScene disables both primitive-indexed reads.
    Buffer colors;
    if (!createBuffer(radiance.size_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, colors)) {
        rayScene_.reset();
        throw std::runtime_error("Cannot allocate Vulkan ray scene radiance");
    }

    // Swap only after a successful build. No pipelines exist before the first
    // draw, and skipping the build always leaves the raster shader usable.
    VkShaderModule shader;
    if (!createModule(kRayFrag, shader)) {
        destroyBuffer(colors);
        rayScene_.reset();
        throw std::runtime_error("Cannot create Vulkan ray-query shader");
    }
    // The first frame submission makes these coherent host writes visible to the shader.
    hasRayRadiance_ = !radiance.empty();
    if (hasRayRadiance_)
        std::memcpy(colors.mem.mapped, radiance.data(), radiance.size_bytes());
    rayRadiance_ = colors;
    vkDestroyShaderModule(device_, modules_[1], nullptr);
    modules_[1] = shader;
}

bool VkRendererImpl::createPipelineObjects(std::string& error)
{
    const VkShaderStageFlags vf = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    {
        VkDescriptorSetLayoutBinding b[] = {
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, vf, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount = enableRays_ ? std::size(b) : 2;
        ci.pBindings = b;
        if (vkCreateDescriptorSetLayout(device_, &ci, nullptr, &set0Layout_) != VK_SUCCESS) {
            error = "Cannot create Vulkan scene descriptor layout";
            return false;
        }
    }
    {
        VkDescriptorSetLayoutBinding b[] = {
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, vf, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, vf, nullptr},
            {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount = std::size(b);
        ci.pBindings = b;
        if (vkCreateDescriptorSetLayout(device_, &ci, nullptr, &set1Layout_) != VK_SUCCESS) {
            error = "Cannot create Vulkan material descriptor layout";
            return false;
        }
    }
    VkDescriptorSetLayout sets[2] = {set0Layout_, set1Layout_};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(glm::vec4)}; // SpritePC
    pli.setLayoutCount = 2;
    pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(device_, &pli, nullptr, &pipeLayout_) != VK_SUCCESS) {
        error = "vkCreatePipelineLayout failed";
        return false;
    }
    VkPipelineCacheCreateInfo pcci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    vkCreatePipelineCache(device_, &pcci, nullptr, &pipeCache_);

    const std::span<const std::uint32_t> code[] = {kSceneVert, kSceneFrag, kShadowVert, kShadowFrag,
                                                  kSpriteVert, kSpriteFrag, kPostVert, kPostFrag};
    static_assert(std::size(code) == kShaderModuleCount);
    const auto count = worldComposite() ? std::size(code) : 2 * kPostPipeline;
    for (std::size_t i = 0; i < count; ++i) {
        if (!createModule(code[i], modules_[i])) {
            error = "vkCreateShaderModule failed";
            return false;
        }
    }

    if (worldComposite()) {
        worldSampler_ = sampler(Filter::Trilinear, Wrap::Clamp, Wrap::Clamp, true, false);
        if (!worldSampler_) {
            error = "Cannot create Vulkan world sampler";
            return false;
        }
    }

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.compareEnable = VK_TRUE;
    sci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    sci.maxLod = 0.0f;
    vkCreateSampler(device_, &sci, nullptr, &shadowSampler_);
    return true;
}

VkPipeline VkRendererImpl::pipeline(const PipelineKey& key)
{
    const std::uint32_t packed = key.pack();
    if (auto it = pipelines_.find(packed); it != pipelines_.end()) {
        ++profile_.pipelineCacheHits;
        return it->second;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[i].module = modules_[key.kind * 2 + i];
        stages[i].pName = "main";
    }

    VkVertexInputBindingDescription bind{};
    std::vector<VkVertexInputAttributeDescription> attrs;
    if (key.kind == 2) {
        bind = {0, sizeof(SpriteVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        attrs = {{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(SpriteVertex, x)},
                 {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(SpriteVertex, u)},
                 {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(SpriteVertex, color)}};
    } else if (key.kind != kPostPipeline) {
        bind = {0, sizeof(Vertex), key.instanced ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
        attrs = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
                 {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
                 {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv0)},
                 {3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv1)},
                 {4, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, color)}};
        if (key.kind == 1) // shadow.vert consumes only position, uv0 and colour
            attrs = {attrs[0], attrs[2], attrs[4]};
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = key.kind == kPostPipeline ? 0 : 1;
    vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = std::uint32_t(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    const auto topo = PrimitiveTopology(key.topology);
    ia.topology = topo == PrimitiveTopology::Lines           ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                  : topo == PrimitiveTopology::TriangleStrip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                                                             : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = kFrontFace;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = key.kind == 1 ? VK_SAMPLE_COUNT_1_BIT : samples_;

    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    // Scene draws always test so that GL_ALWAYS can still write depth.
    ds.depthTestEnable = key.kind != kPostPipeline;
    ds.depthWriteEnable = key.kind == 1;
    ds.depthCompareOp = key.kind == 1 ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS;

    VkPipelineColorBlendAttachmentState cb{};
    cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blendState(key.blend, cb);
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = key.kind == 1 ? 0 : 1;
    cbs.pAttachments = &cb;

    const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                  VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
                                  VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE};
    VkPipelineDynamicStateCreateInfo dsi{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsi.dynamicStateCount = key.kind == 0 ? std::size(dyn) : 2;
    dsi.pDynamicStates = dyn;

    const VkFormat colorFmt = kColorFormat;
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = key.kind == 1 ? 0 : 1;
    ri.pColorAttachmentFormats = &colorFmt;
    ri.depthAttachmentFormat = kDepthFormat;

    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.pNext = &ri;
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cbs;
    ci.pDynamicState = &dsi;
    ci.layout = pipeLayout_;
    VkPipeline p = VK_NULL_HANDLE;
    const auto start = std::chrono::steady_clock::now();
    if (const auto result = vkCreateGraphicsPipelines(device_, pipeCache_, 1, &ci, nullptr, &p); result != VK_SUCCESS)
        throw std::runtime_error("Vulkan graphics pipeline " + std::to_string(packed) +
                                 " creation failed (" + std::to_string(result) + ")");
    profile_.pipelineBuildMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ++profile_.pipelineBuilds;
    pipelines_[packed] = p;
    return p;
}

RingAlloc VkRendererImpl::ringAlloc(VkDeviceSize size, VkDeviceSize align)
{
    FrameSlot& f = frames_[slot_];
    if (!f.ring.empty()) {
        RingChunk& c = f.ring.back();
        const VkDeviceSize off = (c.used + align - 1) / align * align;
        if (off + size <= c.buf.size) {
            c.used = off + size;
            return {std::uint32_t(f.ring.size() - 1), c.buf.buffer, off, static_cast<char*>(c.buf.mem.mapped) + off};
        }
    }
    RingChunk c;
    const VkDeviceSize want = std::max({kRingChunkSize, size, f.ring.empty() ? 0 : f.ring.back().buf.size * 2});
    if (!createBuffer(want,
                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                      true, c.buf)) {
        std::fprintf(stderr, "[vulkan] out of memory for frame ring (%llu bytes)\n", (unsigned long long)want);
        std::abort();
    }
    setName(VK_OBJECT_TYPE_BUFFER, std::uint64_t(c.buf.buffer), "frameRing");
    c.used = size;
    f.ring.push_back(c);
    return {std::uint32_t(f.ring.size() - 1), c.buf.buffer, 0, c.buf.mem.mapped};
}

VkDescriptorSet VkRendererImpl::allocSet(VkDescriptorSetLayout layout)
{
    FrameSlot& f = frames_[slot_];
    for (;;) {
        if (f.descPoolCursor == f.descPools.size()) {
            constexpr std::uint32_t maxSets = 1024;
            const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, maxSets},
                                                  {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * maxSets},
                                                  {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 16},
                                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16}};
            VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            ci.maxSets = maxSets;
            ci.poolSizeCount = enableRays_ ? std::size(sizes) : 2;
            ci.pPoolSizes = sizes;
            VkDescriptorPool p = VK_NULL_HANDLE;
            if (vkCreateDescriptorPool(device_, &ci, nullptr, &p) != VK_SUCCESS)
                throw std::runtime_error("Cannot create Vulkan descriptor pool");
            f.descPools.push_back(p);
        }
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = f.descPools[f.descPoolCursor];
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;
        VkDescriptorSet s = VK_NULL_HANDLE;
        const auto result = vkAllocateDescriptorSets(device_, &ai, &s);
        if (result == VK_SUCCESS) return s;
        if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
            throw std::runtime_error("Vulkan descriptor allocation failed (" + std::to_string(result) + ")");
        ++f.descPoolCursor;
    }
}

VkDescriptorSet VkRendererImpl::set0For(std::uint32_t chunk, bool shadowPass)
{
    RingChunk& c = frames_[slot_].ring[chunk];
    VkDescriptorSet& s = shadowPass ? c.set0Shadow : c.set0;
    if (s)
        return s;
    s = allocSet(set0Layout_);
    VkDescriptorBufferInfo bi{c.buf.buffer, 0, sizeof(FrameUBO)};
    VkDescriptorImageInfo ii{shadowSampler_, shadowPass ? dummyShadow_.view : shadowMap_.view,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w[4]{};
    w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &bi, nullptr};
    w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr};
    const auto world = rayScene_.handle();
    VkWriteDescriptorSetAccelerationStructureKHR acceleration{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, nullptr, 1, &world};
    w[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &acceleration, s, 2, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
    VkDescriptorBufferInfo colors{rayRadiance_.buffer, 0, rayRadiance_.size};
    w[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &colors, nullptr};
    vkUpdateDescriptorSets(device_, world ? std::size(w) : 2, w, 0, nullptr);
    return s;
}

VkDescriptorSet VkRendererImpl::set1For(std::uint32_t chunk, TextureHandle base, TextureHandle second, TextureHandle env,
                                        TextureHandle snowField, TextureHandle powderLight, bool aniso)
{
    const Texture& tb = texOrWhite(base);
    const Texture& ts = texOrWhite(second);
    const Texture& te = texOrWhite(env);
    const Texture& tf = texOrWhite(snowField);
    const Texture& tp = texOrWhite(powderLight);
    // Serials distinguish recycled handles; streamed pixel updates keep the same image view and sampler.
    const FrameSlot::MaterialKey key{chunk, tb.serial, ts.serial, te.serial, tf.serial, tp.serial, aniso};
    FrameSlot& f = frames_[slot_];
    if (auto it = f.set1Cache.find(key); it != f.set1Cache.end())
        return it->second;
    VkDescriptorSet s = allocSet(set1Layout_);
    VkDescriptorBufferInfo bi{f.ring[chunk].buf.buffer, 0, sizeof(DrawUBO)};
    const auto smp = [aniso](const Texture& t) { return aniso ? t.sampler : t.isoSampler; };
    VkDescriptorImageInfo ii[3] = {{smp(tb), tb.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                   {smp(ts), ts.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                   {smp(te), te.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkDescriptorImageInfo field{tf.isoSampler, tf.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo powder{tp.isoSampler, tp.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w[4]{};
    w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &bi, nullptr};
    w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 1, 0, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ii, nullptr, nullptr};
    // The snow field is visible to the vertex shader, so it needs its own write.
    w[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 4, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &field, nullptr, nullptr};
    w[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, 5, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &powder, nullptr, nullptr};
    vkUpdateDescriptorSets(device_, std::size(w), w, 0, nullptr);
    f.set1Cache.emplace(key, s);
    return s;
}

// ----------------------------------------------------------------------------------------------------------
// Frame

void VkRendererImpl::markLost()
{
    lost_ = true;
    for (TextureHandle h : pendingTextureUploads_)
        textures_.get(h)->stream->pendingRows = {};
    pendingTextureUploads_.clear();
}

void VkRendererImpl::collectGpuTime(FrameSlot& f, FrameStats& stats, std::uint64_t publicationFrame)
{
    stats.gpuMs = -1.0;
    stats.gpuPassMs.fill(-1.0);
    stats.gpuFrameAge = 0;
    if (!f.submitted || !f.timestamped)
        return;
    f.timestamped = false; // results consumed; the slot's next frame records new ones
    const unsigned count = opts_.profilePasses ? f.passQueries.queryCount() : 2;
    std::uint64_t ts[PassQueries::maxQueries];
    // Without WAIT or PARTIAL, only SUCCESS means every recorded query is available.
    if (vkGetQueryPoolResults(device_, f.queries, 0, count, count * sizeof(ts[0]), ts, sizeof(ts[0]),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
    // Rebase to frame start before interpreting the pairs, including across a counter wrap.
    const auto start = ts[0];
    for (unsigned i = 1; i < count; ++i)
        ts[i] = (ts[i] - start) & timestampMask_;
    ts[0] = 0;
    const double msPerTick = physProps_.limits.timestampPeriod * 1e-6;
    stats.gpuMs = double(ts[1]) * msPerTick;
    stats.gpuFrameAge = publicationFrame - f.submittedFrame;
    if (opts_.profilePasses)
        stats.gpuPassMs = f.passQueries.durations({ts, count}, msPerTick);
}

unsigned VkRendererImpl::beginPassTiming(GpuPass pass)
{
    FrameSlot& f = frames_[slot_];
    if (!opts_.profilePasses || !f.timestamped)
        return 0;
    const unsigned first = f.passQueries.reserve(pass);
    // Sample the same completion stage at both boundaries so a batch excludes prior draws.
    if (first)
        vkCmdWriteTimestamp2(f.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, f.queries, first);
    return first;
}

void VkRendererImpl::endPassTiming(unsigned first)
{
    if (first) {
        FrameSlot& f = frames_[slot_];
        vkCmdWriteTimestamp2(f.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, f.queries, first + 1);
    }
}

bool VkRendererImpl::beginFrame(const glm::vec4& clearColor)
{
    lastStats_.gpuMs = -1.0; // A skipped frame must not publish the previous sample again.
    lastStats_.gpuPassMs.fill(-1.0);
    lastStats_.gpuFrameAge = 0;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (lost_ || w <= 0 || h <= 0 || (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED))
        return false;

    slot_ = std::uint32_t(frameNumber_ % kFramesInFlight);
    FrameSlot& f = frames_[slot_];
    if (vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX) == VK_ERROR_DEVICE_LOST) {
        markLost();
        return false;
    }
    // Publish the retired slot's timings only when this frame reaches endFrame.
    curStats_ = FrameStats{};
    collectGpuTime(f, curStats_, frameNumber_);
    f.submitted = false;
    for (auto& g : f.garbage)
        g();
    f.garbage.clear();
    // Keep only the largest ring chunk; older ones are no longer referenced by the GPU.
    while (f.ring.size() > 1) {
        destroyBuffer(f.ring.front().buf);
        f.ring.erase(f.ring.begin());
    }
    for (auto& c : f.ring) {
        c.used = 0;
        c.set0 = c.set0Shadow = VK_NULL_HANDLE;
    }
    for (auto p : f.descPools)
        vkResetDescriptorPool(device_, p, 0);
    f.descPoolCursor = 0;
    f.set1Cache.clear();

    if ((std::uint32_t(w) != targetW_ || std::uint32_t(h) != targetH_) &&
        !createTargets(std::uint32_t(w), std::uint32_t(h))) {
        markLost();
        throw std::runtime_error("Failed to resize Vulkan render targets");
    }

    // Acquire (skipped for hidden windows: render offscreen only, readback still works).
    presentThisFrame_ = false;
    const bool hidden = SDL_GetWindowFlags(window_) & SDL_WINDOW_HIDDEN;
    if (surface_ && !hidden) {
        if (swapchainDirty_ || !swapchain_ ||
            swapExtent_.width != std::uint32_t(w) || swapExtent_.height != std::uint32_t(h))
            createSwapchain();
        if (swapchain_) {
            VkResult r = vkAcquireNextImageKHR(device_, swapchain_, 1'000'000'000ull, f.acquired, VK_NULL_HANDLE, &imageIndex_);
            if (r == VK_ERROR_OUT_OF_DATE_KHR) {
                createSwapchain();
                if (swapchain_)
                    r = vkAcquireNextImageKHR(device_, swapchain_, 1'000'000'000ull, f.acquired, VK_NULL_HANDLE, &imageIndex_);
            }
            if (r == VK_SUBOPTIMAL_KHR) {
                swapchainDirty_ = true;
                r = VK_SUCCESS;
            }
            if (r == VK_ERROR_DEVICE_LOST || r == VK_ERROR_SURFACE_LOST_KHR) {
                markLost();
                return false; // the slot's fence is still signalled
            }
            presentThisFrame_ = r == VK_SUCCESS;
        }
    }

    vkResetFences(device_, 1, &f.fence);
    vkResetCommandPool(device_, f.pool, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(f.cmd, &bi);
    f.timestamped = f.queries != VK_NULL_HANDLE;
    if (f.timestamped) {
        if (opts_.profilePasses)
            f.passQueries.reset();
        vkCmdResetQueryPool(f.cmd, f.queries, 0, opts_.profilePasses ? PassQueries::maxQueries : 2);
        vkCmdWriteTimestamp2(f.cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, f.queries, 0);
    }

    for (TextureHandle h : pendingTextureUploads_) {
        Texture& t = *textures_.get(h);
        const auto rows = std::exchange(t.stream->pendingRows, TextureRows{});
        recordTextureStreamUpload(f.cmd, t, t.stagingOffset(frameNumber_), rows);
    }
    pendingTextureUploads_.clear();

    // The two frame slots share these targets. UNDEFINED discards their
    // contents, but the layout transition must still follow prior stores.
    drawingWorld_ = world_.image != VK_NULL_HANDLE;
    prepareColor(f.cmd);
    if (msaaColor_.image)
        barrier(f.cmd, msaaColor_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    const VkPipelineStageFlags2 depthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barrier(f.cmd, depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthStages,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    clearColor_ = clearColor;
    inFrame_ = true;
    mode_ = Mode::None;
    viewport_ = {0, 0, w, h};
    draws_.clear();
    spriteVerts_.clear();
    spriteBatches_.clear();
    beginMainRendering(VK_ATTACHMENT_LOAD_OP_CLEAR);
    return true;
}

void VkRendererImpl::prepareColor(VkCommandBuffer cmd)
{
    VkPipelineStageFlags2 prior = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    if (drawingWorld_)
        prior |= VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier(cmd, activeColor().image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, prior, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
}

void VkRendererImpl::beginMainRendering(VkAttachmentLoadOp colorLoad)
{
    VkCommandBuffer cmd = frames_[slot_].cmd;
    const bool clear = colorLoad == VK_ATTACHMENT_LOAD_OP_CLEAR;
    if (!clear) {
        // Dynamic rendering has no implicit dependencies between instances. Keep depth
        // across both interruptions and order reuse of the MSAA attachment after resolve.
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = mb.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        mb.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        mb.dstAccessMask = mb.srcAccessMask | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                           VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    }
    const VkImageView target = drawingWorld_ ? worldBase_ : color_.view;
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = colorLoad;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca.clearValue.color = {{clearColor_.r, clearColor_.g, clearColor_.b, clearColor_.a}};
    if (msaaColor_.image) {
        ca.imageView = msaaColor_.view;
        ca.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        ca.resolveImageView = target;
        ca.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    } else {
        ca.imageView = target;
    }
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    da.imageView = depth_.view;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    da.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    da.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {targetW_, targetH_}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    ri.pDepthAttachment = &da;
    vkCmdBeginRendering(cmd, &ri);
    rendering_ = true;
}

void VkRendererImpl::endMainRendering()
{
    if (!rendering_)
        return;
    vkCmdEndRendering(frames_[slot_].cmd);
    rendering_ = false;
}

void VkRendererImpl::applyViewport(VkCommandBuffer cmd, const Rect& r, std::uint32_t fbW, std::uint32_t fbH)
{
    // Rects are top-left origin window pixels; shaders flip Y in clip space, so the viewport is used as-is.
    VkViewport vp{float(r.x), float(r.y), float(r.w), float(r.h), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    const int x0 = std::clamp(r.x, 0, int(fbW)), y0 = std::clamp(r.y, 0, int(fbH));
    const int x1 = std::clamp(r.x + r.w, 0, int(fbW)), y1 = std::clamp(r.y + r.h, 0, int(fbH));
    VkRect2D sc{{x0, y0}, {std::uint32_t(std::max(x1 - x0, 0)), std::uint32_t(std::max(y1 - y0, 0))}};
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

void VkRendererImpl::setViewport(const Rect& r)
{
    if (!inFrame_)
        return;
    flush();
    viewport_ = r;
    // docs/RENDERING.md: setViewport clears depth inside the rect (colour kept).
    const int x0 = std::clamp(r.x, 0, int(targetW_)), y0 = std::clamp(r.y, 0, int(targetH_));
    const int x1 = std::clamp(r.x + r.w, 0, int(targetW_)), y1 = std::clamp(r.y + r.h, 0, int(targetH_));
    if (x1 > x0 && y1 > y0) {
        VkClearAttachment ca{VK_IMAGE_ASPECT_DEPTH_BIT, 0, {}};
        ca.clearValue.depthStencil = {1.0f, 0};
        VkClearRect cr{{{x0, y0}, {std::uint32_t(x1 - x0), std::uint32_t(y1 - y0)}}, 0, 1};
        vkCmdClearAttachments(frames_[slot_].cmd, 1, &ca, 1, &cr);
    }
}

void VkRendererImpl::setScene(const SceneParams& p)
{
    if (!inFrame_)
        return;
    flush();
    scene_ = p;
    if (!hasRayRadiance_) {
        scene_.bounceRays = scene_.reflectionRays = 0;
        scene_.denoiseRays = false;
    }
    mode_ = Mode::Scene;
}

void VkRendererImpl::draw(const DrawItem& item)
{
    if (!inFrame_ || mode_ != Mode::Scene)
        return;
    Mesh* m = meshes_.get(item.mesh);
    if (!m)
        return;
    DrawRec d;
    d.indexed = m->indexCount > 0;
    const std::uint32_t total = d.indexed ? m->indexCount : m->vertexCount;
    if (item.firstIndex >= total)
        return;
    d.first = item.firstIndex;
    d.count = item.indexCount ? std::min(item.indexCount, total - item.firstIndex) : total - item.firstIndex;
    if (!m->versions.empty()) {
        auto& version = m->versions.front();
        version.reusableFrame = frameNumber_ + kFramesInFlight;
        d.vb = version.data.buffer;
        if (m->fixedIndices) {
            d.ib = m->ib.buffer;
        } else {
            d.ib = version.data.buffer;
            d.iOff = VkDeviceSize(m->vertexCount) * sizeof(Vertex);
        }
    } else if (m->dynamic) {
        if (m->streamedFrame != frameNumber_) {
            const VkDeviceSize vs = m->cpuVertices.size() * sizeof(Vertex), is = m->cpuIndices.size() * 4;
            RingAlloc a = ringAlloc(vs + is, 16);
            std::memcpy(a.ptr, m->cpuVertices.data(), vs);
            if (is)
                std::memcpy(static_cast<char*>(a.ptr) + vs, m->cpuIndices.data(), is);
            m->streamBuf = a.buffer;
            m->streamVOff = a.offset;
            m->streamIOff = a.offset + vs;
            m->streamedFrame = frameNumber_;
        }
        d.vb = d.ib = m->streamBuf;
        d.vOff = m->streamVOff;
        d.iOff = m->streamIOff;
    } else {
        d.vb = m->vb.buffer;
        d.ib = m->ib.buffer;
    }
    d.topology = m->topology;
    d.item = item;
    draws_.push_back(d);
}

void VkRendererImpl::setCanvas(glm::vec2 canvasSize, const Rect& windowRect)
{
    if (!inFrame_)
        return;
    flush();
    canvasSize_ = canvasSize;
    canvasRect_ = windowRect;
    mode_ = Mode::Canvas;
}

void VkRendererImpl::sprite(const Sprite& s)
{
    if (!inFrame_ || mode_ != Mode::Canvas)
        return;
    const std::uint32_t first = std::uint32_t(spriteVerts_.size());
    appendSpriteQuad(spriteVerts_, s, canvasSize_, canvasRect_);
    if (!spriteBatches_.empty() && spriteBatches_.back().texture == s.texture && spriteBatches_.back().blend == s.blend)
        spriteBatches_.back().vertexCount += 6;
    else
        spriteBatches_.push_back({s.texture, s.blend, first, 6});
}

void VkRendererImpl::flush()
{
    if (mode_ == Mode::Scene)
        flushScene();
    else if (mode_ == Mode::Canvas)
        flushSprites();
    draws_.clear();
    spriteVerts_.clear();
    spriteBatches_.clear();
}

void VkRendererImpl::recordDraw(VkCommandBuffer cmd, const DrawRec& d, std::uint8_t kind, RingAlloc frameUbo,
                                DrawState& bound)
{
    const Material& mat = d.item.material;
    PipelineKey key;
    key.kind = kind;
    key.topology = std::uint8_t(d.topology);
    key.instanced = d.item.quadInstances != 0;
    if (kind == 0) key.blend = attachmentBlend(mat.blend);
    VkPipeline p = pipeline(key);
    if (p != bound.pipeline)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    if (kind == 0) {
        // Vulkan 1.3 dynamic state persists across scene pipeline binds.
        // Set all three again after any fixed-state pass.
        const bool first = bound.pipeline == VK_NULL_HANDLE;
        const bool write = mat.depthWrite && blendWritesDepth(mat.blend);
        if (first || bound.cull != mat.cull)
            vkCmdSetCullMode(cmd, mat.cull == CullMode::Back ? VK_CULL_MODE_BACK_BIT :
                                  mat.cull == CullMode::Front ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE);
        if (first || bound.depthTest != mat.depthTest)
            vkCmdSetDepthCompareOp(cmd, mat.depthTest ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS);
        if (first || bound.depthWrite != write)
            vkCmdSetDepthWriteEnable(cmd, write);
        bound.cull = mat.cull;
        bound.depthTest = mat.depthTest;
        bound.depthWrite = write;
    }
    bound.pipeline = p;
    RingAlloc du = ringAlloc(sizeof(DrawUBO), physProps_.limits.minUniformBufferOffsetAlignment);
    *static_cast<DrawUBO*>(du.ptr) = makeDrawUBO(d.item);
    VkDescriptorSet s0 = set0For(frameUbo.chunk, kind == 1);
    VkDescriptorSet s1 = set1For(du.chunk, mat.baseTexture, mat.secondTexture, mat.envTexture, mat.snowField,
                                mat.powderLight, mat.anisotropic);
    const std::uint32_t off0 = std::uint32_t(frameUbo.offset), off1 = std::uint32_t(du.offset);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &s0, 1, &off0);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &s1, 1, &off1);
    vkCmdBindVertexBuffers(cmd, 0, 1, &d.vb, &d.vOff);
    if (d.indexed) {
        vkCmdBindIndexBuffer(cmd, d.ib, d.iOff, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, d.count, std::max(1u, d.item.quadInstances), d.first, 0, 0);
    } else {
        vkCmdDraw(cmd, d.count, 1, d.first, 0);
    }
    ++curStats_.drawCalls;
    if (kind == 1)
        ++curStats_.shadowDrawCalls;
    curStats_.triangles += d.topology == PrimitiveTopology::Triangles       ? d.count / 3 * std::max(1u, d.item.quadInstances)
                               : d.topology == PrimitiveTopology::TriangleStrip ? (d.count >= 3 ? d.count - 2 : 0)
                                                                                : 0;
}

void VkRendererImpl::renderShadowMap(RingAlloc frameUbo)
{
    VkCommandBuffer cmd = frames_[slot_].cmd;
    endMainRendering();
    barrier(cmd, shadowMap_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    da.imageView = shadowMap_.view;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    da.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {kShadowMapSize, kShadowMapSize}};
    ri.layerCount = 1;
    ri.pDepthAttachment = &da;
    vkCmdBeginRendering(cmd, &ri);
    applyViewport(cmd, {0, 0, int(kShadowMapSize), int(kShadowMapSize)}, kShadowMapSize, kShadowMapSize);
    DrawState bound;
    const unsigned first = beginPassTiming(GpuPass::shadow);
    for (const DrawRec& d : draws_) // casters in submission order
        if (castsShadow(d.item.material))
            recordDraw(cmd, d, 1, frameUbo, bound);
    endPassTiming(first);
    vkCmdEndRendering(cmd);
    barrier(cmd, shadowMap_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    beginMainRendering(VK_ATTACHMENT_LOAD_OP_LOAD);
}

void VkRendererImpl::flushScene()
{
    VkCommandBuffer cmd = frames_[slot_].cmd;
    RingAlloc fu = ringAlloc(sizeof(FrameUBO), physProps_.limits.minUniformBufferOffsetAlignment);
    items_.clear();
    for (const DrawRec& d : draws_)
        items_.push_back(d.item);
    const bool shadowMap = sceneNeedsShadowMap(scene_, items_);
    *static_cast<FrameUBO*>(fu.ptr) = makeFrameUBO(scene_, shadowMap);
    if (shadowMap)
        renderShadowMap(fu);
    applyViewport(cmd, viewport_, targetW_, targetH_);
    DrawState bound;
    drawOrder(items_, order_);
    const unsigned first = order_.empty() ? 0 : beginPassTiming(GpuPass::scene);
    for (std::uint32_t i : order_)
        recordDraw(cmd, draws_[i], 0, fu, bound);
    endPassTiming(first);
}

void VkRendererImpl::flushSprites()
{
    if (spriteVerts_.empty())
        return;
    VkCommandBuffer cmd = frames_[slot_].cmd;
    const VkDeviceSize vs = spriteVerts_.size() * sizeof(SpriteVertex);
    RingAlloc va = ringAlloc(vs, 16);
    std::memcpy(va.ptr, spriteVerts_.data(), vs);
    const Rect full{0, 0, int(targetW_), int(targetH_)};
    applyViewport(cmd, full, targetW_, targetH_);
    // Viewport = whole window, scissor = canvas rect.
    const int x0 = std::clamp(canvasRect_.x, 0, int(targetW_)), y0 = std::clamp(canvasRect_.y, 0, int(targetH_));
    const int x1 = std::clamp(canvasRect_.x + canvasRect_.w, 0, int(targetW_));
    const int y1 = std::clamp(canvasRect_.y + canvasRect_.h, 0, int(targetH_));
    const VkRect2D sc{{x0, y0}, {std::uint32_t(std::max(x1 - x0, 0)), std::uint32_t(std::max(y1 - y0, 0))}};
    vkCmdSetScissor(cmd, 0, 1, &sc);
    VkPipeline bound = VK_NULL_HANDLE;
    const unsigned first = beginPassTiming(GpuPass::sprites);
    for (const SpriteBatch& b : spriteBatches_) {
        PipelineKey key;
        key.kind = 2;
        key.blend = attachmentBlend(b.blend);
        key.topology = std::uint8_t(PrimitiveTopology::Triangles);
        VkPipeline p = pipeline(key);
        if (!p)
            continue;
        if (p != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
            bound = p;
        }
        const glm::vec4 target(float(targetW_), float(targetH_), b.blend == BlendMode::AlphaTest ? 1.0f : 0.0f,
                                 opts_.uiSharp ? 1.0f : 0.0f);
        vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(target), &target);
        // Sprites read only the texture of set 1; the (unused) DrawUBO slot points at the vertex chunk.
        VkDescriptorSet s1 = set1For(va.chunk, b.texture, 0, 0, 0, 0, false); // the 2D canvas is never anisotropic
        const std::uint32_t off1 = 0;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &s1, 1, &off1);
        vkCmdBindVertexBuffers(cmd, 0, 1, &va.buffer, &va.offset);
        vkCmdDraw(cmd, b.vertexCount, 1, b.firstVertex, 0);
        ++curStats_.drawCalls;
        ++curStats_.spriteDrawCalls;
        curStats_.triangles += b.vertexCount / 3;
    }
    endPassTiming(first);
}

void VkRendererImpl::prepareWorldTexture(VkCommandBuffer cmd)
{
    constexpr auto color = VK_IMAGE_ASPECT_COLOR_BIT;
    constexpr auto source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    constexpr auto dest = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto blit = VK_PIPELINE_STAGE_2_BLIT_BIT;
    constexpr auto fragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    constexpr auto output = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkImage image = world_.image;
    if (worldLevels_ == 1) {
        barrier(cmd, image, color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, sampled, output,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, fragment, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        return;
    }

    // Mip zero is already exact, including the dynamic-rendering MSAA resolve.
    // The previous frame slot can still be sampling the rest of the chain.
    barrier(cmd, image, color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, source, output,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, blit, VK_ACCESS_2_TRANSFER_READ_BIT);
    barrier(cmd, image, color, VK_IMAGE_LAYOUT_UNDEFINED, dest, fragment, VK_ACCESS_2_NONE,
            blit, VK_ACCESS_2_TRANSFER_WRITE_BIT, worldLevels_ - 1, 1);
    VkImageBlit2 region{VK_STRUCTURE_TYPE_IMAGE_BLIT_2};
    VkBlitImageInfo2 bi{VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2};
    bi.srcImage = bi.dstImage = image;
    bi.srcImageLayout = source;
    bi.dstImageLayout = dest;
    bi.regionCount = 1;
    bi.pRegions = &region;
    bi.filter = VK_FILTER_LINEAR;
    VkOffset3D size{int(targetW_), int(targetH_), 1};
    for (std::uint32_t level = 1; level < worldLevels_; ++level) {
        region.srcSubresource = {color, level - 1, 0, 1};
        region.dstSubresource = {color, level, 0, 1};
        region.srcOffsets[1] = size;
        size = {std::max(1, size.x / 2), std::max(1, size.y / 2), 1};
        region.dstOffsets[1] = size;
        vkCmdBlitImage2(cmd, &bi);
        if (level + 1 < worldLevels_)
            barrier(cmd, image, color, dest, source, blit, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    blit, VK_ACCESS_2_TRANSFER_READ_BIT, 1, level);
    }
    barrier(cmd, image, color, source, sampled, blit | output,
            VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            fragment, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, worldLevels_ - 1);
    barrier(cmd, image, color, dest, sampled, blit, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            fragment, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, 1, worldLevels_ - 1);
}

void VkRendererImpl::compositeWorld()
{
    if (!inFrame_ || !drawingWorld_)
        return;
    flush();
    VkCommandBuffer cmd = frames_[slot_].cmd;
    const unsigned first = beginPassTiming(GpuPass::scene);
    endMainRendering();
    prepareWorldTexture(cmd);
    drawingWorld_ = false;
    prepareColor(cmd);
    beginMainRendering(VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    applyViewport(cmd, {0, 0, int(targetW_), int(targetH_)}, targetW_, targetH_);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline({kPostPipeline}));

    // Only binding 1 is statically used. The shared material layout still takes
    // one dynamic offset for the unused DrawUBO, as in the sprite pass.
    const VkDescriptorSet set = allocSet(set1Layout_);
    const VkDescriptorImageInfo info{worldSampler_, world_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1,
                                     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &info};
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    const std::uint32_t offset = 0;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &set, 1, &offset);
    const glm::vec4 flags(opts_.bloom ? 1.0f : 0.0f, opts_.autoExposure ? 1.0f : 0.0f, 0.0f, 0.0f);
    vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(flags), &flags);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    ++curStats_.drawCalls;
    ++curStats_.triangles;
    endPassTiming(first);
}

void VkRendererImpl::endFrame(FrameSync sync)
{
    if (!inFrame_)
        return;
    const auto check = [&](VkResult result, const char* operation) {
        if (result == VK_SUCCESS)
            return true;
        // A failed submission can leave the slot fence unsignalled and its image acquired.
        markLost();
        haveFrame_ = false;
        if (result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR)
            return false;
        throw std::runtime_error(std::string(operation) + " failed during Vulkan frame (" +
                                 std::to_string(result) + ")");
    };
    flush();
    mode_ = Mode::None;
    endMainRendering();
    FrameSlot& f = frames_[slot_];
    VkCommandBuffer cmd = f.cmd;
    barrier(cmd, activeColor().image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    if (presentThisFrame_) {
        VkImage sw = swapImages_[imageIndex_];
        // Swapchain acquire semaphore is waited at BLIT stage, so the layout transition must happen there too.
        barrier(cmd, sw, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_BLIT_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageBlit2 region{VK_STRUCTURE_TYPE_IMAGE_BLIT_2};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[1] = {int(targetW_), int(targetH_), 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstOffsets[1] = {int(swapExtent_.width), int(swapExtent_.height), 1};
        VkBlitImageInfo2 bi{VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2};
        bi.srcImage = activeColor().image;
        bi.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bi.dstImage = sw;
        bi.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bi.regionCount = 1;
        bi.pRegions = &region;
        bi.filter = VK_FILTER_NEAREST;
        vkCmdBlitImage2(cmd, &bi);
        barrier(cmd, sw, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    }
    if (f.timestamped)
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, f.queries, 1);
    inFrame_ = false;
    if (!check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer"))
        return;

    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cbi.commandBuffer = cmd;
    VkSemaphoreSubmitInfo waitInfo{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    waitInfo.semaphore = f.acquired;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
    VkSemaphoreSubmitInfo signalInfo{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    if (presentThisFrame_) {
        signalInfo.semaphore = renderDone_[imageIndex_];
        si.waitSemaphoreInfoCount = 1;
        si.pWaitSemaphoreInfos = &waitInfo;
        si.signalSemaphoreInfoCount = 1;
        si.pSignalSemaphoreInfos = &signalInfo;
    }
    if (!check(vkQueueSubmit2(queue_, 1, &si, f.fence), "vkQueueSubmit2"))
        return;
    f.submittedFrame = frameNumber_;
    f.submitted = true;
    if (presentThisFrame_) {
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &renderDone_[imageIndex_];
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain_;
        pi.pImageIndices = &imageIndex_;
        const VkResult r = vkQueuePresentKHR(queue_, &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
            swapchainDirty_ = true;
        else if (!check(r, "vkQueuePresentKHR"))
            return;
    }
    if (sync == FrameSync::complete &&
        !check(vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences"))
        return;
    activeColor().layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    haveFrame_ = true;
    lastStats_ = curStats_;
    ++frameNumber_;
}

bool VkRendererImpl::readback(std::vector<std::uint8_t>& rgba, int& width, int& height)
{
    if (!haveFrame_ || inFrame_)
        return false;
    const VkDeviceSize size = VkDeviceSize(targetW_) * targetH_ * 4;
    Buffer buf;
    // Cached system memory: CPU reads from (ReBAR) device-local memory are uncached and take tens of ms per frame.
    if (!createBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, buf, VK_MEMORY_PROPERTY_HOST_CACHED_BIT))
        return false;
    vkQueueWaitIdle(queue_);
    const auto lastFrame = frameNumber_ - 1;
    collectGpuTime(frames_[lastFrame % kFramesInFlight], lastStats_, lastFrame);
    immediate([&](VkCommandBuffer cmd) {
        VkBufferImageCopy c{};
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.imageExtent = {targetW_, targetH_, 1};
        vkCmdCopyImageToBuffer(cmd, activeColor().image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf.buffer, 1, &c);
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    });
    rgba.resize(size);
    std::memcpy(rgba.data(), buf.mem.mapped, size);
    for (std::size_t i = 3; i < rgba.size(); i += 4)
        rgba[i] = 255; // presented frames are opaque (matches GL readback)
    width = int(targetW_);
    height = int(targetH_);
    destroyBuffer(buf);
    return true;
}

void VkRendererImpl::resize(int, int)
{
    // Targets follow the window's pixel size at the next beginFrame; the swapchain is rebuilt there too.
    swapchainDirty_ = true;
}

void VkRendererImpl::setVsync(bool on)
{
    if (on == vsync_)
        return;
    vsync_ = on;
    swapchainDirty_ = true;
}

} // namespace

std::uint32_t validationMessageCount()
{
    return g_validationMessages.load();
}

std::unique_ptr<IRenderer> createRenderer(SDL_Window* window, const InitOptions& opts, std::string& error)
{
    auto r = std::make_unique<VkRendererImpl>();
    if (!r->init(window, opts, error))
        return nullptr;
    return r;
}

} // namespace hr::render::vk
