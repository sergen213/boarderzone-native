// OpenGL 4.5 core backend (DSA). Spec: docs/RENDERING.md. Shading lives in the shared GLSL
// (src/render/shaders), uniform contents and draw order in src/render/shader_interface.
#include "render_gl/gl_renderer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <GL/glcorearb.h>
#include <SDL3/SDL.h>

#include "render/canvas.h"
#include "render/kernels.h"
#include "render/pass_queries.h"
#include "render/shader_interface.h"

extern const char* const hr_gl_shader_scene_vert;
extern const char* const hr_gl_shader_scene_frag;
extern const char* const hr_gl_shader_shadow_vert;
extern const char* const hr_gl_shader_shadow_frag;
extern const char* const hr_gl_shader_sprite_vert;
extern const char* const hr_gl_shader_sprite_frag;
extern const char* const hr_gl_shader_post_vert;
extern const char* const hr_gl_shader_post_frag;

#ifndef GL_TEXTURE_MAX_ANISOTROPY
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#endif

namespace hr::render::gl {
namespace {

#define HR_GL_FN(type, name) type name = nullptr;
#include "gl_functions.inc"
#undef HR_GL_FN

// Returns the first entry point the current context lacks, or nullptr.
const char* loadGlFunctions()
{
    const char* missing = nullptr;
#define HR_GL_FN(type, name) \
    if (!(name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name))) && !missing) missing = #name;
#include "gl_functions.inc"
#undef HR_GL_FN
    return missing;
}

constexpr GLuint kUboFrame = 0, kUboDraw = 1, kUboSprite = 2;
constexpr GLuint kUnitBase = 0, kUnitSecond = 1, kUnitEnv = 2, kUnitShadow = 3;
constexpr GLuint kUnitSnowField = 4, kUnitPowderLight = 5;
constexpr GLuint kUnitGroundLight = 6, kUnitGroundNormal = 7;
constexpr int kTimerQueries = 4;
// The CPU runs at most this far ahead of the GPU: beginFrame waits, uploads never do. Two, as in Vulkan,
// left the GPU idle often enough to cost a sixth of the live frame rate.
constexpr std::uint64_t kFramesInFlight = 3;
// Uploads staged while no frame is drawn (minimised window) before the GPU is waited for, so that neither
// they nor the driver's command memory pile up.
constexpr unsigned kMaxUndrawnUploads = 1024;
constexpr std::size_t kMaxUndrawnBytes = 64 << 20;
// New compute buffers are zero-filled by copies from a buffer of zeros: on NVIDIA, glClearNamedBufferSubData
// of a new buffer can wait for the GPU for hundreds of milliseconds.
constexpr std::size_t kZeroBytes = 1 << 20;
// What Compute::barrier() must order: later dispatches, buffer updates and reads, texture copies and draws.
constexpr GLbitfield kComputeBarriers = GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT |
                                        GL_PIXEL_BUFFER_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT |
                                        GL_COMMAND_BARRIER_BIT;

struct GlTimerSlot {
    std::array<GLuint, PassQueries::maxQueries> ids{};
    PassQueries passes;
    bool pending = false;
    // First and last command of the compute work issued before this frame's start timestamp.
    std::array<GLuint, 2> preCompute{};
    bool hasPreCompute = false;
};

struct GlBuffer {
    GLuint id = 0;
    std::size_t bytes = 0;
    bool vertices = false;
    bool indirect = false;
};

void endPassTimer(GLuint endQuery)
{
    if (endQuery)
        glQueryCounter(endQuery, GL_TIMESTAMP);
}

// Staging for uploads that never wait for the GPU: one persistently mapped slice per frame in flight and one
// for the frame being prepared, so the slice written is one the GPU has finished with. Slices grow when a
// frame needs more, and keep their largest block.
class UploadRing {
public:
    struct Range {
        GLuint buffer;
        std::size_t offset;
        std::byte* data;
    };
    Range allocate(std::size_t bytes, std::size_t align)
    {
        auto& blocks = slices_[slice_];
        std::size_t offset = (used_ + align - 1) / align * align;
        if (blocks.empty() || offset + bytes > blocks.back().size) {
            constexpr GLbitfield access = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
            Block block;
            // Room for everything this frame has staged so far, so the kept block soon holds a whole frame.
            block.size = std::max(kBlockBytes, (total_ + bytes) / 2 * 3);
            glCreateBuffers(1, &block.buffer);
            glNamedBufferStorage(block.buffer, GLsizeiptr(block.size), nullptr, access);
            block.data =
                static_cast<std::byte*>(glMapNamedBufferRange(block.buffer, 0, GLsizeiptr(block.size), access));
            if (!block.data)
                throw std::runtime_error("OpenGL: cannot map upload memory");
            blocks.push_back(block);
            offset = 0;
        }
        used_ = offset + bytes;
        total_ += bytes;
        return {blocks.back().buffer, offset, blocks.back().data + offset};
    }
    std::size_t pending() const { return total_; } // bytes handed out since the slice was last rewound
    // The next frame's slice. The GPU has finished the frame that last used it.
    void next()
    {
        slice_ = (slice_ + 1) % slices_.size();
        rewind();
    }
    // Reuses the current slice; the GPU has finished reading it.
    void rewind()
    {
        auto& blocks = slices_[slice_];
        if (blocks.size() > 1) {
            for (auto block = blocks.begin(); block != blocks.end() - 1; ++block)
                glDeleteBuffers(1, &block->buffer); // unmaps
            blocks.erase(blocks.begin(), blocks.end() - 1);
        }
        used_ = total_ = 0;
    }
    void destroy()
    {
        for (auto& blocks : slices_) {
            for (const Block& block : blocks)
                glDeleteBuffers(1, &block.buffer);
            blocks.clear();
        }
    }

private:
    struct Block {
        GLuint buffer = 0;
        std::byte* data = nullptr;
        std::size_t size = 0;
    };
    static constexpr std::size_t kBlockBytes = 1 << 20;

    std::array<std::vector<Block>, kFramesInFlight + 1> slices_;
    std::size_t slice_ = 0, used_ = 0, total_ = 0;
};

struct GlTexture {
    GLuint id = 0;
    std::uint32_t w = 0, h = 0, levels = 1;
    GLuint iso = 0; // sampler object with the same filtering minus anisotropy; 0 = the texture is isotropic
    MipRounding mipRounding = MipRounding::Nearest;
    bool streaming = false;
};

struct GlMesh {
    GLuint vao = 0, vbo = 0, ibo = 0;
    std::uint32_t vertexCount = 0, indexCount = 0;
    GLenum mode = GL_TRIANGLES;
    GLenum usage = GL_STATIC_DRAW;
    bool fixedIndices = false;
    bool queued = false;
};

struct SpriteBatch {
    std::uint32_t first = 0, count = 0;
    TextureHandle texture = 0;
    BlendMode blend = BlendMode::AlphaBlend;
};

std::atomic<std::uint32_t> g_debugMessages{0};

void APIENTRY debugCallback(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*)
{
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION)
        return;
    if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR || type == GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR)
        ++g_debugMessages;
    SDL_LogMessage(SDL_LOG_CATEGORY_RENDER,
                   type == GL_DEBUG_TYPE_ERROR ? SDL_LOG_PRIORITY_ERROR : SDL_LOG_PRIORITY_WARN, "GL: %s", msg);
}

GLuint compileProgram(std::initializer_list<std::pair<GLenum, const char*>> sources, RendererProfile& profile,
                      std::string& error)
{
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    auto stage = [&](GLenum type, const char* src) -> GLuint {
        const GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        const auto start = Clock::now();
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        profile.shaderBuildMs += Milliseconds(Clock::now() - start).count();
        ++profile.shaderBuilds;
        if (!ok) {
            char log[4096] = {};
            glGetShaderInfoLog(s, sizeof log, nullptr, log);
            error += std::string("GLSL compile error: ") + log;
            glDeleteShader(s);
            return 0;
        }
        return s;
    };
    std::array<GLuint, 2> shaders{};
    std::size_t count = 0;
    bool compiled = true;
    for (const auto& [type, src] : sources)
        compiled &= (shaders[count++] = stage(type, src)) != 0;
    if (!compiled) {
        for (const GLuint shader : shaders)
            glDeleteShader(shader);
        return 0;
    }
    const GLuint p = glCreateProgram();
    for (std::size_t i = 0; i < count; ++i)
        glAttachShader(p, shaders[i]);
    const auto start = Clock::now();
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    profile.pipelineBuildMs += Milliseconds(Clock::now() - start).count();
    ++profile.pipelineBuilds;
    for (const GLuint shader : shaders)
        glDeleteShader(shader);
    if (!ok) {
        char log[4096] = {};
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        error += std::string("GLSL link error: ") + log;
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

GLenum glWrap(Wrap w)
{
    return w == Wrap::Clamp ? GL_CLAMP_TO_EDGE : w == Wrap::Mirror ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

GLenum glTopology(PrimitiveTopology t)
{
    return t == PrimitiveTopology::TriangleStrip ? GL_TRIANGLE_STRIP
         : t == PrimitiveTopology::Lines         ? GL_LINES
                                                 : GL_TRIANGLES;
}

void applyBlend(BlendMode b)
{
    switch (b) {
    case BlendMode::Opaque:
    case BlendMode::AlphaTest: glDisable(GL_BLEND); return;
    case BlendMode::SumCoverage:
    case BlendMode::Sum: glBlendFunc(GL_ONE, GL_ONE); break;
    case BlendMode::AlphaCoverage:
    case BlendMode::AlphaBlend: glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); break;
    case BlendMode::Premultiplied: glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
    case BlendMode::Additive: glBlendFunc(GL_SRC_ALPHA, GL_ONE); break;
    case BlendMode::Modulate: glBlendFunc(GL_DST_COLOR, GL_ZERO); break;
    case BlendMode::InverseModulate: glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR); break;
    }
    glEnable(GL_BLEND);
}

class GlRenderer final : public IRenderer, public WorldComposite, private Compute {
public:
    GlRenderer(SDL_Window* window, const InitOptions& opts) : window_(window), opts_(opts) {}
    ~GlRenderer() override;

    bool init(std::string& error);

    Backend backend() const override { return Backend::OpenGL; }
    const Capabilities& capabilities() const override { return caps_; }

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
    WorldComposite* worldComposite() override { return postProg_ ? this : nullptr; }
    void compositeWorld() override;
    Compute* compute() override { return this; }
    void setCanvas(glm::vec2 canvasSize, const Rect& windowRect) override;
    void sprite(const Sprite& s) override;
    void endFrame(FrameSync sync) override;
    bool readback(std::vector<std::uint8_t>& rgba, int& width, int& height) override;
    void resize(int width, int height) override;
    void setVsync(bool on) override;
    FrameStats stats() const override { return lastStats_; }
    RendererProfile profile() const override { return profile_; }
    bool deviceLost() const override { return lost_; }

private:
    // Compute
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

    GlBuffer* findBuffer(BufferHandle h);
    GlBuffer& buffer(BufferHandle h); // throws on an unknown handle
    UploadRing::Range stage(std::size_t bytes, std::size_t align);
    void waitForFrame();
    void openTimer();
    void computeBegins();
    void computeEnds();
    void flush();
    void flushScene();
    void flushSprites();
    GLsizei timerCapacity() const { return opts_.profilePasses ? PassQueries::maxQueries : 2; }
    GLuint beginPassTimer(GpuPass pass);
    bool ensureTargets(int w, int h);
    void destroyTargets();
    GLuint mainTarget() const { return msFbo_ ? msFbo_ : fbo_; }
    void bindMainTarget();
    void setScissorRect(const Rect& r) const; // window pixels, top-left origin
    void drawMesh(const DrawItem& item);
    GLuint textureId(TextureHandle h) const;
    // Binds texture + sampler to a unit; aniso=false samples an anisotropic texture through its isotropic sampler.
    void bindTexture(GLuint unit, TextureHandle h, bool aniso) const;
    void bindFieldTexture(GLuint unit, TextureHandle h, GLuint& bound) const;
    void updateTextureRows(const GlTexture& t, std::span<const std::uint8_t> rgba,
                           std::uint32_t firstRow, std::uint32_t rowCount);
    void uploadTextureRows(const GlTexture& t, std::span<const std::uint8_t> rgba,
                           std::uint32_t firstRow, std::uint32_t rowCount);
    void uploadTexture(const GlTexture& t, std::span<const std::uint8_t> rgba,
                       std::span<const std::vector<std::uint8_t>> mips);
    void uploadMeshVertices(GlMesh& m, std::span<const Vertex> v);
    void uploadMeshIndices(GlMesh& m, std::span<const std::uint32_t> i);

    SDL_Window* window_;
    InitOptions opts_;
    SDL_GLContext ctx_ = nullptr;
    Capabilities caps_;

    GLuint sceneProg_ = 0, shadowProg_ = 0, spriteProg_ = 0;
    GLuint postProg_ = 0, postVao_ = 0, postUbo_ = 0;
    GLuint whiteTex_ = 0, boundSnowField_ = 0, boundPowderLight_ = 0;
    GLuint frameUbo_ = 0, drawUbo_ = 0, spriteUbo_ = 0;
    GLint uboAlign_ = 256;

    // Offscreen targets: colourTex_/depthRb_ on fbo_; msaa adds msFbo_ resolved into fbo_ at endFrame.
    int width_ = 0, height_ = 0;
    GLuint fbo_ = 0, colorTex_ = 0, depthRb_ = 0;
    GLuint msFbo_ = 0, msColorRb_ = 0, msDepthRb_ = 0;
    GLuint postTex_ = 0;
    std::vector<GLuint> postFbos_; // one colour-only attachment per world mip level
    GLuint shadowFbo_ = 0, shadowTex_ = 0;

    GLuint spriteVao_ = 0, spriteVbo_ = 0;
    std::array<GlTimerSlot, kTimerQueries> timers_{};
    int queryIndex_ = 0;

    std::vector<GlTexture> textures_;
    std::map<std::uint32_t, GLuint> isoSamplers_; // by mag filter / wrap
    std::vector<GlMesh> meshes_;
    std::vector<std::uint32_t> freeTextures_, freeMeshes_;

    std::vector<GlBuffer> buffers_;
    std::vector<std::uint32_t> freeBuffers_;
    std::vector<GLuint> kernels_;
    std::map<std::string, KernelHandle, std::less<>> kernelNames_;
    UploadRing uploads_; // compute buffer updates and dispatch constants
    std::array<GLsync, kFramesInFlight> frameFences_{};
    std::uint64_t frameNumber_ = 0;
    unsigned undrawnUploads_ = 0;
    GLuint zeros_ = 0;
    GLuint bufferSlots_ = 0, textureSlots_ = 0;
    std::array<GLint, 3> maxGroups_{};
    GLint64 maxStorageBytes_ = 0;
    bool unbarriered_ = false; // dispatches have written since the last memory barrier
    bool timerOpen_ = false;   // the current timer slot belongs to the frame being prepared
    GLuint computeEnd_ = 0;    // end query of the compute pass open inside the frame

    enum class Pass { None, Scene, Sprites } pass_ = Pass::None;
    bool inFrame_ = false;
    SceneParams scene_;
    Rect viewport_;
    std::vector<DrawItem> queue_;
    std::vector<std::uint32_t> order_;
    std::vector<std::uint8_t> drawData_;
    glm::vec2 canvasSize_{800, 600};
    Rect canvasRect_;
    std::vector<SpriteVertex> spriteVerts_;
    std::vector<SpriteBatch> spriteBatches_;
    FrameStats stats_, lastStats_;
    RendererProfile profile_;
    bool hasFrame_ = false;
    bool robust_ = false; // context created with LOSE_CONTEXT_ON_RESET: glGetGraphicsResetStatus is meaningful
    bool lost_ = false;
};

bool GlRenderer::init(std::string& error)
{
    // Robust context first (GPU resets become detectable); drivers without robustness get a plain one.
    const int flags = opts_.validation ? SDL_GL_CONTEXT_DEBUG_FLAG : 0;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, flags | SDL_GL_CONTEXT_ROBUST_ACCESS_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_RESET_NOTIFICATION, SDL_GL_CONTEXT_RESET_LOSE_CONTEXT);
    ctx_ = SDL_GL_CreateContext(window_);
    robust_ = ctx_ != nullptr;
    if (!ctx_) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, flags);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_RESET_NOTIFICATION, SDL_GL_CONTEXT_RESET_NO_NOTIFICATION);
        ctx_ = SDL_GL_CreateContext(window_);
    }
    if (!ctx_) {
        error = std::string("SDL_GL_CreateContext: ") + SDL_GetError();
        return false;
    }
    SDL_GL_MakeCurrent(window_, ctx_);
    const char* missingFn = loadGlFunctions();
    if (!glGetIntegerv) {
        error = "OpenGL: glGetIntegerv not found";
        return false;
    }
    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major * 10 + minor < 45) {
        error = "OpenGL 4.5 core required, got " + std::to_string(major) + "." + std::to_string(minor);
        return false;
    }
    if (missingFn) {
        error = std::string("OpenGL: driver lacks ") + missingFn;
        return false;
    }
    caps_.deviceName = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    caps_.driverVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    GLint maxTex = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    caps_.maxTextureSize = std::uint32_t(maxTex);
    bool aniso = major * 10 + minor >= 46;
    GLint extCount = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extCount);
    for (GLint i = 0; i < extCount && !aniso; ++i) {
        const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
        aniso = !std::strcmp(e, "GL_ARB_texture_filter_anisotropic") || !std::strcmp(e, "GL_EXT_texture_filter_anisotropic");
    }
    if (aniso)
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &caps_.maxAnisotropy);

    if (opts_.validation) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(debugCallback, nullptr);
    }
    // Keep the same top-down raster grid (including MSAA sample positions) and
    // post-projection depth range as Vulkan. Clip control preserves CCW winding.
    glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
    if (opts_.msaaSamples > 1) {
        // GL may round an unsupported count up. Like Vulkan, choose a count
        // supported by both attachments without exceeding the user's request.
        auto sampleCounts = [](GLenum format) {
            GLint count = 0;
            glGetInternalformativ(GL_RENDERBUFFER, format, GL_NUM_SAMPLE_COUNTS, 1, &count);
            std::vector<GLint> samples(count);
            glGetInternalformativ(GL_RENDERBUFFER, format, GL_SAMPLES, count, samples.data());
            return samples;
        };
        const auto color = sampleCounts(GL_RGBA8);
        const auto depth = sampleCounts(GL_DEPTH_COMPONENT32F);
        while (opts_.msaaSamples > 1 &&
               (std::find(color.begin(), color.end(), opts_.msaaSamples) == color.end() ||
                std::find(depth.begin(), depth.end(), opts_.msaaSamples) == depth.end()))
            opts_.msaaSamples /= 2;
    }
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &uboAlign_);
    SDL_GL_SetSwapInterval(opts_.vsync ? 1 : 0);

    sceneProg_ = compileProgram({{GL_VERTEX_SHADER, hr_gl_shader_scene_vert},
                                   {GL_FRAGMENT_SHADER, hr_gl_shader_scene_frag}},
                                  profile_, error);
    shadowProg_ = compileProgram({{GL_VERTEX_SHADER, hr_gl_shader_shadow_vert},
                                   {GL_FRAGMENT_SHADER, hr_gl_shader_shadow_frag}},
                                  profile_, error);
    spriteProg_ = compileProgram({{GL_VERTEX_SHADER, hr_gl_shader_sprite_vert},
                                   {GL_FRAGMENT_SHADER, hr_gl_shader_sprite_frag}},
                                  profile_, error);
    if (!sceneProg_ || !shadowProg_ || !spriteProg_)
        return false;
    if (opts_.bloom || opts_.autoExposure) {
        postProg_ = compileProgram({{GL_VERTEX_SHADER, hr_gl_shader_post_vert},
                                    {GL_FRAGMENT_SHADER, hr_gl_shader_post_frag}},
                                   profile_, error);
        if (!postProg_)
            return false;
        glCreateVertexArrays(1, &postVao_); // fullscreen triangle from gl_VertexID
        const SpritePC pc{glm::vec4(opts_.bloom ? 1.0f : 0.0f, opts_.autoExposure ? 1.0f : 0.0f, 0.0f, 0.0f)};
        glCreateBuffers(1, &postUbo_);
        glNamedBufferData(postUbo_, sizeof pc, &pc, GL_STATIC_DRAW);
    }

    glCreateTextures(GL_TEXTURE_2D, 1, &whiteTex_);
    glTextureStorage2D(whiteTex_, 1, GL_RGBA8, 1, 1);
    const std::uint32_t white = 0xFFFFFFFFu;
    glTextureSubImage2D(whiteTex_, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTextureParameteri(whiteTex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(whiteTex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    ++profile_.textureCreates;
    profile_.textureUploadBytes += sizeof white;

    glCreateBuffers(1, &frameUbo_);
    glNamedBufferData(frameUbo_, sizeof(FrameUBO), nullptr, GL_DYNAMIC_DRAW);
    glCreateBuffers(1, &drawUbo_);
    glCreateBuffers(1, &spriteUbo_);
    glNamedBufferData(spriteUbo_, sizeof(SpritePC), nullptr, GL_DYNAMIC_DRAW);

    glCreateTextures(GL_TEXTURE_2D, 1, &shadowTex_);
    glTextureStorage2D(shadowTex_, 1, GL_DEPTH_COMPONENT32F, kShadowMapSize, kShadowMapSize);
    glTextureParameteri(shadowTex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(shadowTex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(shadowTex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(shadowTex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTextureParameteri(shadowTex_, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTextureParameteri(shadowTex_, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glCreateFramebuffers(1, &shadowFbo_);
    glNamedFramebufferTexture(shadowFbo_, GL_DEPTH_ATTACHMENT, shadowTex_, 0);
    glNamedFramebufferDrawBuffer(shadowFbo_, GL_NONE);
    glNamedFramebufferReadBuffer(shadowFbo_, GL_NONE);

    glCreateVertexArrays(1, &spriteVao_);
    glCreateBuffers(1, &spriteVbo_);
    glVertexArrayVertexBuffer(spriteVao_, 0, spriteVbo_, 0, sizeof(SpriteVertex));
    glEnableVertexArrayAttrib(spriteVao_, 0);
    glEnableVertexArrayAttrib(spriteVao_, 1);
    glEnableVertexArrayAttrib(spriteVao_, 2);
    glVertexArrayAttribFormat(spriteVao_, 0, 2, GL_FLOAT, GL_FALSE, offsetof(SpriteVertex, x));
    glVertexArrayAttribFormat(spriteVao_, 1, 2, GL_FLOAT, GL_FALSE, offsetof(SpriteVertex, u));
    glVertexArrayAttribFormat(spriteVao_, 2, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(SpriteVertex, color));
    for (GLuint a = 0; a < 3; ++a)
        glVertexArrayAttribBinding(spriteVao_, a, 0);

    for (auto& timer : timers_) {
        glCreateQueries(GL_TIMESTAMP, timerCapacity(), timer.ids.data());
        glCreateQueries(GL_TIMESTAMP, 2, timer.preCompute.data());
    }

    GLint storageBlocks = 0, storageBindings = 0, textureUnits = 0;
    glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &storageBlocks);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &storageBindings);
    glGetIntegerv(GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS, &textureUnits);
    bufferSlots_ = std::min({kKernelBuffers, GLuint(storageBlocks), GLuint(storageBindings)});
    textureSlots_ = std::min(kKernelTextures, GLuint(textureUnits));
    for (GLuint axis = 0; axis < 3; ++axis)
        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, axis, &maxGroups_[axis]);
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &maxStorageBytes_);
    glCreateBuffers(1, &zeros_);
    glNamedBufferStorage(zeros_, kZeroBytes, nullptr, 0);
    glClearNamedBufferSubData(zeros_, GL_R32UI, 0, kZeroBytes, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
    glFrontFace(GL_CCW);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_DITHER);
    return true;
}

GlRenderer::~GlRenderer()
{
    if (!ctx_)
        return;
    SDL_GL_MakeCurrent(window_, ctx_);
    for (auto& t : textures_)
        glDeleteTextures(1, &t.id);
    for (auto& m : meshes_) {
        glDeleteVertexArrays(1, &m.vao);
        glDeleteBuffers(1, &m.vbo);
        glDeleteBuffers(1, &m.ibo);
    }
    destroyTargets();
    for (const auto& timer : timers_) {
        glDeleteQueries(timerCapacity(), timer.ids.data());
        glDeleteQueries(2, timer.preCompute.data());
    }
    for (const auto& b : buffers_)
        glDeleteBuffers(1, &b.id);
    for (const GLuint program : kernels_)
        glDeleteProgram(program);
    uploads_.destroy();
    for (const GLsync fence : frameFences_)
        glDeleteSync(fence);
    glDeleteBuffers(1, &zeros_);
    const GLuint bufs[] = {frameUbo_, drawUbo_, spriteUbo_, spriteVbo_, postUbo_};
    glDeleteBuffers(5, bufs);
    glDeleteVertexArrays(1, &spriteVao_);
    glDeleteVertexArrays(1, &postVao_);
    glDeleteFramebuffers(1, &shadowFbo_);
    const GLuint texs[] = {shadowTex_, whiteTex_};
    glDeleteTextures(2, texs);
    glDeleteProgram(sceneProg_);
    glDeleteProgram(shadowProg_);
    glDeleteProgram(spriteProg_);
    glDeleteProgram(postProg_);
    for (const auto& [k, s] : isoSamplers_)
        glDeleteSamplers(1, &s);
    SDL_GL_DestroyContext(ctx_);
}

// ---- resources ------------------------------------------------------------------------------------

void GlRenderer::uploadTextureRows(const GlTexture& t, std::span<const std::uint8_t> rgba,
                                   std::uint32_t firstRow, std::uint32_t rowCount)
{
    const auto rowBytes = std::size_t(t.w) * 4;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTextureSubImage2D(t.id, 0, 0, GLint(firstRow), GLsizei(t.w), GLsizei(rowCount),
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba.data() + rowBytes * firstRow);
    profile_.textureUploadBytes += rowBytes * rowCount;
}

void GlRenderer::uploadTexture(const GlTexture& t, std::span<const std::uint8_t> rgba,
                               std::span<const std::vector<std::uint8_t>> mips)
{
    uploadTextureRows(t, rgba, 0, t.h);
    for (std::uint32_t l = 1; l < t.levels; ++l) {
        glTextureSubImage2D(t.id, GLint(l), 0, 0, GLsizei(std::max(1u, t.w >> l)), GLsizei(std::max(1u, t.h >> l)),
                            GL_RGBA, GL_UNSIGNED_BYTE, mips[l - 1].data());
        profile_.textureUploadBytes += mips[l - 1].size();
    }
}

TextureHandle GlRenderer::createTexture(const TextureDesc& d)
{
    if (!d.width || !d.height || d.pixels.size() / 4 / d.width < d.height)
        return 0;
    GlTexture t;
    t.w = d.width;
    t.h = d.height;
    t.mipRounding = d.mipRounding;
    t.streaming = d.streaming;
    const auto mips = !t.streaming && d.generateMips ? buildMipChain(t.w, t.h, d.pixels, t.mipRounding)
                                                     : std::vector<std::vector<std::uint8_t>>{};
    t.levels = std::uint32_t(mips.size()) + 1;
    glCreateTextures(GL_TEXTURE_2D, 1, &t.id);
    glTextureStorage2D(t.id, GLsizei(t.levels), GL_RGBA8, GLsizei(t.w), GLsizei(t.h));
    uploadTexture(t, d.pixels, mips);
    const Filter filter = d.streaming ? Filter::Linear : d.filter;
    const bool tri = filter == Filter::Trilinear && t.levels > 1;
    const GLenum mag = filter == Filter::Nearest ? GL_NEAREST : GL_LINEAR;
    const GLenum minFilter = tri ? GL_LINEAR_MIPMAP_LINEAR :
                             filter == Filter::BilinearMip && t.levels > 1 ? GL_LINEAR_MIPMAP_NEAREST : mag;
    glTextureParameteri(t.id, GL_TEXTURE_MIN_FILTER, GLint(minFilter));
    glTextureParameteri(t.id, GL_TEXTURE_MAG_FILTER, GLint(mag));
    glTextureParameteri(t.id, GL_TEXTURE_WRAP_S, GLint(glWrap(d.wrapU)));
    glTextureParameteri(t.id, GL_TEXTURE_WRAP_T, GLint(glWrap(d.wrapV)));
    glTextureParameteri(t.id, GL_TEXTURE_MAX_LEVEL, GLint(t.levels - 1));
    if (tri && caps_.maxAnisotropy > 1.0f && opts_.anisotropy > 1.0f) {
        glTextureParameterf(t.id, GL_TEXTURE_MAX_ANISOTROPY, std::clamp(opts_.anisotropy, 1.0f, caps_.maxAnisotropy));
        const std::uint32_t key = mag | std::uint32_t(d.wrapU) << 16 | std::uint32_t(d.wrapV) << 20;
        GLuint& s = isoSamplers_[key];
        if (!s) {
            glCreateSamplers(1, &s);
            glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, GLint(mag));
            glSamplerParameteri(s, GL_TEXTURE_WRAP_S, GLint(glWrap(d.wrapU)));
            glSamplerParameteri(s, GL_TEXTURE_WRAP_T, GLint(glWrap(d.wrapV)));
        }
        t.iso = s;
    }
    if (opts_.validation && !d.debugName.empty())
        glObjectLabel(GL_TEXTURE, t.id, GLsizei(d.debugName.size()), d.debugName.data());

    ++profile_.textureCreates;
    if (!freeTextures_.empty()) {
        const std::uint32_t slot = freeTextures_.back();
        freeTextures_.pop_back();
        textures_[slot] = t;
        return slot + 1;
    }
    textures_.push_back(t);
    return TextureHandle(textures_.size());
}

void GlRenderer::updateTexture(TextureHandle h, std::span<const std::uint8_t> rgba)
{
    if (!h || h > textures_.size() || !textures_[h - 1].id)
        return;
    const GlTexture& t = textures_[h - 1];
    updateTextureRows(t, rgba, 0, t.h);
}

void GlRenderer::updateTextureRows(TextureHandle h, std::span<const std::uint8_t> rgba,
                                   std::uint32_t firstRow, std::uint32_t rowCount)
{
    if (!h || h > textures_.size() || !textures_[h - 1].id)
        return;
    updateTextureRows(textures_[h - 1], rgba, firstRow, rowCount);
}

void GlRenderer::updateTextureRows(const GlTexture& t, std::span<const std::uint8_t> rgba,
                                   std::uint32_t firstRow, std::uint32_t rowCount)
{
    if (!rowCount || firstRow >= t.h || rowCount > t.h - firstRow || rgba.size() / 4 / t.w < t.h)
        return;
    if (t.levels == 1) {
        uploadTextureRows(t, rgba, t.streaming ? firstRow : 0, t.streaming ? rowCount : t.h);
        return;
    }
    const auto mips = buildMipChain(t.w, t.h, rgba, t.mipRounding);
    uploadTexture(t, rgba, mips);
}

void GlRenderer::destroyTexture(TextureHandle h)
{
    if (!h || h > textures_.size() || !textures_[h - 1].id)
        return;
    flush(); // queued draws may still reference it
    GlTexture& t = textures_[h - 1];
    if (boundSnowField_ == t.id)
        boundSnowField_ = 0;
    if (boundPowderLight_ == t.id)
        boundPowderLight_ = 0;
    glDeleteTextures(1, &t.id);
    t = {};
    freeTextures_.push_back(h - 1);
}

GLuint GlRenderer::textureId(TextureHandle h) const
{
    return h && h <= textures_.size() && textures_[h - 1].id ? textures_[h - 1].id : whiteTex_;
}

void GlRenderer::bindTexture(GLuint unit, TextureHandle h, bool aniso) const
{
    glBindTextureUnit(unit, textureId(h));
    const GLuint s = !aniso && h && h <= textures_.size() ? textures_[h - 1].iso : 0;
    glBindSampler(unit, s);
}

void GlRenderer::bindFieldTexture(GLuint unit, TextureHandle h, GLuint& bound) const
{
    const GLuint id = textureId(h);
    if (id != bound) {
        // Field units use the streamed texture's own linear sampling.
        glBindTextureUnit(unit, id);
        bound = id;
    }
}

void GlRenderer::uploadMeshVertices(GlMesh& m, std::span<const Vertex> v)
{
    glNamedBufferData(m.vbo, GLsizeiptr(std::max<std::size_t>(v.size_bytes(), 4)), v.empty() ? nullptr : v.data(), m.usage);
    profile_.meshUploadBytes += v.size_bytes();
    m.vertexCount = std::uint32_t(v.size());
}

void GlRenderer::uploadMeshIndices(GlMesh& m, std::span<const std::uint32_t> i)
{
    glNamedBufferData(m.ibo, GLsizeiptr(std::max<std::size_t>(i.size_bytes(), 4)), i.empty() ? nullptr : i.data(),
                      m.fixedIndices ? GL_STATIC_DRAW : m.usage);
    profile_.meshUploadBytes += i.size_bytes();
    m.indexCount = std::uint32_t(i.size());
}

MeshHandle GlRenderer::createMesh(const MeshDesc& d)
{
    if (d.fixedIndices && (!d.dynamic || !d.retainUpdates || d.indices.empty()))
        throw std::invalid_argument("Fixed indices require a retained dynamic mesh with indices");

    GlMesh m;
    m.mode = glTopology(d.topology);
    m.usage = d.dynamic ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW;
    m.fixedIndices = d.fixedIndices;
    glCreateVertexArrays(1, &m.vao);
    glCreateBuffers(1, &m.vbo);
    glCreateBuffers(1, &m.ibo);
    uploadMeshVertices(m, d.vertices);
    uploadMeshIndices(m, d.indices);
    glVertexArrayVertexBuffer(m.vao, 0, m.vbo, 0, sizeof(Vertex));
    glVertexArrayElementBuffer(m.vao, m.ibo);
    struct Attr {
        GLuint loc;
        GLint n;
        GLenum type;
        GLboolean norm;
        GLuint off;
    };
    const Attr attrs[] = {{0, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, position)},
                          {1, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, normal)},
                          {2, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv0)},
                          {3, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv1)},
                          {4, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, color)}};
    for (const Attr& a : attrs) {
        glEnableVertexArrayAttrib(m.vao, a.loc);
        glVertexArrayAttribFormat(m.vao, a.loc, a.n, a.type, a.norm, a.off);
        glVertexArrayAttribBinding(m.vao, a.loc, 0);
    }
    if (opts_.validation && !d.debugName.empty())
        glObjectLabel(GL_VERTEX_ARRAY, m.vao, GLsizei(d.debugName.size()), d.debugName.data());

    ++profile_.meshCreates;
    if (!freeMeshes_.empty()) {
        const std::uint32_t slot = freeMeshes_.back();
        freeMeshes_.pop_back();
        meshes_[slot] = m;
        return slot + 1;
    }
    meshes_.push_back(m);
    return MeshHandle(meshes_.size());
}

void GlRenderer::updateMesh(MeshHandle h, std::span<const Vertex> v, std::span<const std::uint32_t> i)
{
    if (!h || h > meshes_.size() || !meshes_[h - 1].vao)
        return;
    GlMesh& m = meshes_[h - 1];
    if (m.fixedIndices && !i.empty())
        throw std::invalid_argument("Cannot update fixed mesh indices");

    // An earlier draw of this mesh must see the old contents. Uploading
    // an unrelated decal must not split the scene's shadow caster set.
    if (m.queued)
        flush();
    uploadMeshVertices(m, v);
    if (!m.fixedIndices)
        uploadMeshIndices(m, i);
}

void GlRenderer::destroyMesh(MeshHandle h)
{
    if (!h || h > meshes_.size() || !meshes_[h - 1].vao)
        return;
    flush();
    GlMesh& m = meshes_[h - 1];
    glDeleteVertexArrays(1, &m.vao);
    glDeleteBuffers(1, &m.vbo);
    glDeleteBuffers(1, &m.ibo);
    m = {};
    freeMeshes_.push_back(h - 1);
}

// ---- compute --------------------------------------------------------------------------------------

GlBuffer* GlRenderer::findBuffer(BufferHandle h)
{
    return h && h <= buffers_.size() && buffers_[h - 1].id ? &buffers_[h - 1] : nullptr;
}

GlBuffer& GlRenderer::buffer(BufferHandle h)
{
    if (GlBuffer* b = findBuffer(h))
        return *b;
    throw std::invalid_argument("Unknown compute buffer");
}

// Compute issued before the frame is timed from its first command to its last and added to the frame's GPU
// time; inside the frame it is a pass of its own.
void GlRenderer::computeBegins()
{
    if (inFrame_) {
        if (!computeEnd_)
            computeEnd_ = beginPassTimer(GpuPass::compute);
        return;
    }
    openTimer();
    auto& timer = timers_[queryIndex_];
    if (!timer.hasPreCompute) {
        glQueryCounter(timer.preCompute[0], GL_TIMESTAMP);
        timer.hasPreCompute = true;
    }
}

// Upload space for the next commands. Without frames nothing paces the CPU, so what piles up is waited for.
UploadRing::Range GlRenderer::stage(std::size_t bytes, std::size_t align)
{
    if (!inFrame_ && (++undrawnUploads_ > kMaxUndrawnUploads || uploads_.pending() > kMaxUndrawnBytes)) {
        glFinish();
        uploads_.rewind();
        undrawnUploads_ = 0;
    }
    return uploads_.allocate(bytes, align);
}

void GlRenderer::computeEnds()
{
    // Reissuing the same query moves the end to the latest compute command.
    endPassTimer(inFrame_ ? computeEnd_ : timers_[queryIndex_].preCompute[1]);
}

BufferHandle GlRenderer::createBuffer(const BufferDesc& d)
{
    if (lost_ || !d.bytes || d.bytes > std::size_t(maxStorageBytes_) || (!d.data.empty() && d.data.size() != d.bytes))
        return 0;
    GlBuffer b{0, d.bytes, d.vertices, d.indirect};
    glCreateBuffers(1, &b.id);
    // Device-local storage the CPU never touches: contents arrive by GPU copies and clears.
    const auto size = GLsizeiptr((d.bytes + 3) & ~std::size_t(3));
    glNamedBufferStorage(b.id, size, nullptr, 0);
    if (d.data.empty()) {
        for (GLsizeiptr at = 0; at < size; at += GLsizeiptr(kZeroBytes))
            glCopyNamedBufferSubData(zeros_, b.id, 0, at, std::min<GLsizeiptr>(size - at, kZeroBytes));
    } else {
        const auto from = stage(d.data.size(), 16);
        std::memcpy(from.data, d.data.data(), d.data.size());
        glCopyNamedBufferSubData(from.buffer, b.id, GLintptr(from.offset), 0, GLsizeiptr(d.data.size()));
        profile_.bufferUploadBytes += d.data.size();
    }
    if (opts_.validation && !d.debugName.empty())
        glObjectLabel(GL_BUFFER, b.id, GLsizei(d.debugName.size()), d.debugName.data());

    ++profile_.bufferCreates;
    if (!freeBuffers_.empty()) {
        const std::uint32_t slot = freeBuffers_.back();
        freeBuffers_.pop_back();
        buffers_[slot] = b;
        return slot + 1;
    }
    buffers_.push_back(b);
    return BufferHandle(buffers_.size());
}

void GlRenderer::updateBuffer(BufferHandle h, std::size_t offset, std::span<const std::byte> bytes)
{
    if (lost_)
        return;
    const GlBuffer& b = buffer(h);
    if (offset > b.bytes || bytes.size() > b.bytes - offset)
        throw std::out_of_range("Compute buffer update past its end");
    if (bytes.empty())
        return;
    computeBegins();
    if (unbarriered_)
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const auto from = stage(bytes.size(), 16);
    std::memcpy(from.data, bytes.data(), bytes.size());
    glCopyNamedBufferSubData(from.buffer, b.id, GLintptr(from.offset), GLintptr(offset), GLsizeiptr(bytes.size()));
    computeEnds();
    profile_.bufferUploadBytes += bytes.size();
}

void GlRenderer::destroyBuffer(BufferHandle h)
{
    GlBuffer* b = findBuffer(h);
    if (!b)
        return;
    if (std::ranges::any_of(queue_, [h](const DrawItem& item) { return item.vertices == h || item.indirect == h; }))
        flush();
    glDeleteBuffers(1, &b->id);
    *b = {};
    freeBuffers_.push_back(h - 1);
}

KernelHandle GlRenderer::kernel(std::string_view name)
{
    if (const auto found = kernelNames_.find(name); found != kernelNames_.end())
        return found->second;
    if (lost_)
        return 0;
    KernelHandle handle = 0;
    std::string error;
    if (const KernelSource* source = findKernel(name)) {
        if (const GLuint program = compileProgram({{GL_COMPUTE_SHADER, source->glsl}}, profile_, error)) {
            kernels_.push_back(program);
            handle = KernelHandle(kernels_.size());
        }
    } else {
        error = "no such compute kernel";
    }
    if (!handle)
        std::fprintf(stderr, "[opengl] kernel %.*s: %s\n", int(name.size()), name.data(), error.c_str());
    kernelNames_.emplace(name, handle);
    return handle;
}

void GlRenderer::dispatch(KernelHandle kernel, std::span<const BufferHandle> buffers,
                          std::span<const TextureHandle> textures, std::span<const std::byte> constants,
                          glm::uvec3 groups)
{
    if (lost_)
        return;
    if (!kernel || kernel > kernels_.size())
        throw std::invalid_argument("Unknown compute kernel");
    if (buffers.size() > bufferSlots_ || textures.size() > textureSlots_ ||
        constants.size() > kKernelConstantBytes || constants.size() % 4)
        throw std::invalid_argument("Compute dispatch binds more than the kernel slots allow");
    for (int i = 0; i < 3; ++i)
        if (groups[i] > GLuint(maxGroups_[i]))
            throw std::invalid_argument("Compute dispatch exceeds the device's workgroup count");

    for (std::size_t i = 0; i < buffers.size(); ++i)
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, GLuint(i), buffer(buffers[i]).id);
    for (std::size_t i = 0; i < textures.size(); ++i) {
        const TextureHandle h = textures[i];
        if (h && textureId(h) == whiteTex_)
            throw std::invalid_argument("Unknown compute texture");
        glBindTextureUnit(GLuint(i), textureId(h));
        glBindSampler(GLuint(i), 0);
    }
    if (!textures.empty())
        boundSnowField_ = boundPowderLight_ = 0; // their units may have been taken
    if (!constants.empty()) {
        // The whole block's size is bound, whatever part of it the caller fills.
        const auto at = stage(kKernelConstantBytes, std::size_t(uboAlign_));
        std::memcpy(at.data, constants.data(), constants.size());
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, at.buffer, GLintptr(at.offset), kKernelConstantBytes);
    }
    computeBegins();
    glUseProgram(kernels_[kernel - 1]);
    glDispatchCompute(groups.x, groups.y, groups.z);
    computeEnds();
    unbarriered_ = true;
}

void GlRenderer::barrier()
{
    if (lost_ || !unbarriered_)
        return;
    glMemoryBarrier(kComputeBarriers);
    unbarriered_ = false;
}

void GlRenderer::copyToTexture(BufferHandle from, std::size_t offset, TextureHandle to, std::uint32_t firstRow,
                               std::uint32_t rowCount)
{
    if (lost_)
        return;
    const GlBuffer& b = buffer(from);
    if (!to || to > textures_.size() || !textures_[to - 1].id || !textures_[to - 1].streaming ||
        textures_[to - 1].levels != 1)
        throw std::invalid_argument("Compute copies go into single-level streaming textures");
    const GlTexture& t = textures_[to - 1];
    if (offset % 4 || firstRow > t.h || rowCount > t.h - firstRow || offset > b.bytes ||
        std::size_t(rowCount) * t.w * 4 > b.bytes - offset)
        throw std::out_of_range("Compute texture copy past the end");
    if (!rowCount)
        return;
    computeBegins();
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, b.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTextureSubImage2D(t.id, 0, 0, GLint(firstRow), GLsizei(t.w), GLsizei(rowCount), GL_RGBA, GL_UNSIGNED_BYTE,
                        reinterpret_cast<const void*>(offset));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); // texture uploads pass client memory
    computeEnds();
}

bool GlRenderer::readBuffer(BufferHandle h, std::size_t offset, std::span<std::byte> out)
{
    if (lost_)
        return false;
    if (inFrame_)
        throw std::logic_error("Compute buffers are read back between frames");
    const GlBuffer* b = findBuffer(h);
    if (!b || offset > b->bytes || out.size() > b->bytes - offset)
        return false;
    if (unbarriered_)
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glGetNamedBufferSubData(b->id, GLintptr(offset), GLsizeiptr(out.size()), out.data());
    return true;
}

// ---- targets --------------------------------------------------------------------------------------

void GlRenderer::destroyTargets()
{
    const GLuint fbos[] = {fbo_, msFbo_};
    glDeleteFramebuffers(2, fbos);
    if (!postFbos_.empty()) {
        glDeleteFramebuffers(GLsizei(postFbos_.size()), postFbos_.data());
        postFbos_.clear();
    }
    glDeleteTextures(1, &postTex_);
    postTex_ = 0;
    glDeleteTextures(1, &colorTex_);
    const GLuint rbs[] = {depthRb_, msColorRb_, msDepthRb_};
    glDeleteRenderbuffers(3, rbs);
    fbo_ = msFbo_ = colorTex_ = depthRb_ = msColorRb_ = msDepthRb_ = 0;
    width_ = height_ = 0;
}

bool GlRenderer::ensureTargets(int w, int h)
{
    if (w == width_ && h == height_ && fbo_)
        return true;
    destroyTargets();
    glCreateTextures(GL_TEXTURE_2D, 1, &colorTex_);
    glTextureStorage2D(colorTex_, 1, GL_RGBA8, w, h);
    glCreateRenderbuffers(1, &depthRb_);
    glNamedRenderbufferStorage(depthRb_, GL_DEPTH_COMPONENT32F, w, h);
    glCreateFramebuffers(1, &fbo_);
    glNamedFramebufferTexture(fbo_, GL_COLOR_ATTACHMENT0, colorTex_, 0);
    glNamedFramebufferRenderbuffer(fbo_, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthRb_);
    if (opts_.msaaSamples > 1) {
        glCreateRenderbuffers(1, &msColorRb_);
        glNamedRenderbufferStorageMultisample(msColorRb_, opts_.msaaSamples, GL_RGBA8, w, h);
        glCreateRenderbuffers(1, &msDepthRb_);
        glNamedRenderbufferStorageMultisample(msDepthRb_, opts_.msaaSamples, GL_DEPTH_COMPONENT32F, w, h);
        glCreateFramebuffers(1, &msFbo_);
        glNamedFramebufferRenderbuffer(msFbo_, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColorRb_);
        glNamedFramebufferRenderbuffer(msFbo_, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepthRb_);
    }
    if (glCheckNamedFramebufferStatus(fbo_, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        (msFbo_ && glCheckNamedFramebufferStatus(msFbo_, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE))
        return false;
    if (postProg_) {
        GLsizei levels = 1;
        for (int size = std::max(w, h); size > 1 && (opts_.autoExposure || levels < 5); size /= 2)
            ++levels;
        glCreateTextures(GL_TEXTURE_2D, 1, &postTex_);
        glTextureStorage2D(postTex_, levels, GL_RGBA8, w, h);
        glTextureParameteri(postTex_, GL_TEXTURE_MAX_LEVEL, levels - 1);
        glTextureParameteri(postTex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTextureParameteri(postTex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTextureParameteri(postTex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(postTex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        postFbos_.resize(levels);
        glCreateFramebuffers(levels, postFbos_.data());
        for (GLint level = 0; level < levels; ++level) {
            glNamedFramebufferTexture(postFbos_[level], GL_COLOR_ATTACHMENT0, postTex_, level);
            if (glCheckNamedFramebufferStatus(postFbos_[level], GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                return false;
        }
    }
    width_ = w;
    height_ = h;
    return true;
}

void GlRenderer::bindMainTarget()
{
    glBindFramebuffer(GL_FRAMEBUFFER, mainTarget());
}

void GlRenderer::setScissorRect(const Rect& r) const
{
    glViewport(r.x, r.y, r.w, r.h);
    glScissor(r.x, r.y, r.w, r.h);
}

// ---- frame ----------------------------------------------------------------------------------------

bool GlRenderer::beginFrame(const glm::vec4& clearColor)
{
    // A skipped frame must not publish the previous sample again.
    lastStats_.gpuMs = -1.0;
    lastStats_.gpuPassMs.fill(-1.0);
    lastStats_.gpuFrameAge = 0;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (lost_ || w <= 0 || h <= 0 || (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED)) {
        timerOpen_ = false; // work issued for a skipped frame is not timed
        return false;
    }
    SDL_GL_MakeCurrent(window_, ctx_);
    if (robust_ && glGetGraphicsResetStatus() != GL_NO_ERROR) {
        lost_ = true;
        return false;
    }
    if (!ensureTargets(w, h))
        return false;
    waitForFrame();
    if (lost_)
        return false;

    openTimer();
    auto& timer = timers_[queryIndex_];
    glQueryCounter(timer.ids[0], GL_TIMESTAMP);
    inFrame_ = true;
    computeEnd_ = 0;
    pass_ = Pass::None;
    scene_ = {};
    bindMainTarget();
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearColor(clearColor.r, clearColor.g, clearColor.b, clearColor.a);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    viewport_ = {0, 0, w, h};
    return true;
}

// Blocks until the GPU has finished the frame kFramesInFlight ago: the pacing, and what makes its upload
// slice free again.
void GlRenderer::waitForFrame()
{
    GLsync& fence = frameFences_[frameNumber_ % kFramesInFlight];
    if (!fence)
        return;
    while (glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1'000'000'000) == GL_TIMEOUT_EXPIRED) {
        if (robust_ && glGetGraphicsResetStatus() != GL_NO_ERROR)
            break;
    }
    lost_ = robust_ && glGetGraphicsResetStatus() != GL_NO_ERROR;
    glDeleteSync(fence);
    fence = nullptr;
}

// Once per frame, before its first GPU command: takes the oldest finished sample and frees this frame's slot.
void GlRenderer::openTimer()
{
    if (timerOpen_)
        return;
    timerOpen_ = true;

    // Pair timestamps: the first elapsed-time query on a cold software
    // context can return time since boot. Never count a stale result twice.
    stats_ = {};
    for (int k = 0; k < kTimerQueries; ++k) {
        auto& timer = timers_[(queryIndex_ + k) % kTimerQueries];
        if (!timer.pending)
            continue;
        // A benchmark must read the oldest sample before reusing its slot.
        // Otherwise a GPU more than one lap behind can lose every slow frame.
        // Interactive draws never wait for timing data.
        if (k != 0 || !opts_.profilePasses) {
            GLint avail = 0;
            glGetQueryObjectiv(timer.ids[1], GL_QUERY_RESULT_AVAILABLE, &avail);
            if (!avail)
                break; // Later timestamps on this context cannot be ready yet.
        }
        std::array<std::uint64_t, PassQueries::maxQueries> stamps;
        const auto count = timer.passes.queryCount();
        for (unsigned i = 0; i < count; ++i) {
            GLuint64 stamp = 0;
            glGetQueryObjectui64v(timer.ids[i], GL_QUERY_RESULT, &stamp);
            stamps[i] = stamp;
        }
        std::uint64_t before = 0;
        if (timer.hasPreCompute) {
            GLuint64 first = 0, last = 0;
            glGetQueryObjectui64v(timer.preCompute[0], GL_QUERY_RESULT, &first);
            glGetQueryObjectui64v(timer.preCompute[1], GL_QUERY_RESULT, &last);
            before = last - first;
        }
        if (stamps[0] && stamps[1] >= stamps[0]) {
            stats_.gpuMs = double(stamps[1] - stamps[0] + before) / 1e6;
            // The ring advances once per submission. The slot about to be reused
            // is a full lap old; the last slot scanned is the previous frame.
            stats_.gpuFrameAge = std::uint64_t(kTimerQueries - k);
            if (opts_.profilePasses) {
                stats_.gpuPassMs = timer.passes.durations(std::span(stamps).first(count), 1e-6);
                if (auto& compute = stats_.gpuPassMs[unsigned(GpuPass::compute)]; compute >= 0)
                    compute += double(before) / 1e6;
            }
        }
        timer.pending = false;
        break;
    }
    // Outside benchmarks a still-pending query can be discarded.
    auto& timer = timers_[queryIndex_];
    timer.pending = false;
    timer.hasPreCompute = false;
    timer.passes.reset();
}

void GlRenderer::setViewport(const Rect& r)
{
    flush();
    viewport_ = r;
    bindMainTarget();
    glEnable(GL_SCISSOR_TEST);
    setScissorRect(r);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
}

void GlRenderer::setScene(const SceneParams& p)
{
    flush();
    scene_ = p;
    pass_ = Pass::Scene;
}

void GlRenderer::draw(const DrawItem& item)
{
    if (pass_ != Pass::Scene) {
        flush();
        pass_ = Pass::Scene;
    }
    if (item.mesh && item.mesh <= meshes_.size() && meshes_[item.mesh - 1].vao) {
        const GlMesh& m = meshes_[item.mesh - 1];
        if (item.vertices && (!m.indexCount || !buffer(item.vertices).vertices))
            throw std::invalid_argument("Compute vertices need an indexed mesh and a buffer created for vertices");
        if (!item.vertices && !m.vertexCount && m.indexCount)
            throw std::invalid_argument("A mesh without vertices is drawn with DrawItem::vertices");
        if (item.indirect && (!m.indexCount || !buffer(item.indirect).indirect))
            throw std::invalid_argument("Indirect draws need an indexed mesh and a buffer created for commands");
        queue_.push_back(item);
        meshes_[item.mesh - 1].queued = true;
    }
}

void GlRenderer::compositeWorld()
{
    if (!inFrame_)
        return;
    flush();
    const GLuint sceneEnd = beginPassTimer(GpuPass::scene);
    glDisable(GL_SCISSOR_TEST);
    // Resolve or copy without flipping: both offscreen images are top-down. Use the same
    // linear reductions as Vulkan, including when an odd extent halves to an even one.
    int w = width_, h = height_;
    glBlitNamedFramebuffer(mainTarget(), postFbos_[0], 0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    for (std::size_t level = 1; level < postFbos_.size(); ++level) {
        const int nextW = std::max(w / 2, 1), nextH = std::max(h / 2, 1);
        glBlitNamedFramebuffer(postFbos_[level - 1], postFbos_[level], 0, 0, w, h, 0, 0, nextW, nextH,
                               GL_COLOR_BUFFER_BIT, GL_LINEAR);
        w = nextW;
        h = nextH;
    }

    // Write back into the normal target, retaining depth and MSAA for the HUD.
    bindMainTarget();
    glViewport(0, 0, width_, height_);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glUseProgram(postProg_);
    glBindVertexArray(postVao_);
    glBindBufferBase(GL_UNIFORM_BUFFER, kUboSprite, postUbo_);
    glBindTextureUnit(kUnitBase, postTex_);
    glBindSampler(kUnitBase, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ++stats_.drawCalls;
    ++stats_.triangles;
    endPassTimer(sceneEnd);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void GlRenderer::setCanvas(glm::vec2 canvasSize, const Rect& windowRect)
{
    flush();
    canvasSize_ = canvasSize;
    canvasRect_ = windowRect;
    pass_ = Pass::Sprites;
}

void GlRenderer::sprite(const Sprite& s)
{
    if (pass_ != Pass::Sprites)
        setCanvas(canvasSize_, fitCanvas(canvasSize_, width_, height_));
    const auto first = std::uint32_t(spriteVerts_.size());
    appendSpriteQuad(spriteVerts_, s, canvasSize_, canvasRect_);
    if (!spriteBatches_.empty() && spriteBatches_.back().texture == s.texture && spriteBatches_.back().blend == s.blend)
        spriteBatches_.back().count += 6;
    else
        spriteBatches_.push_back({first, 6, s.texture, s.blend});
}

void GlRenderer::flush()
{
    if (!inFrame_)
        return;
    computeEnd_ = 0; // later compute is timed apart from these draws
    if (pass_ == Pass::Scene)
        flushScene();
    else if (pass_ == Pass::Sprites)
        flushSprites();
    pass_ = Pass::None;
}

void GlRenderer::drawMesh(const DrawItem& item)
{
    const GlMesh& m = meshes_[item.mesh - 1];
    glBindVertexArray(m.vao);
    const bool indexed = m.indexCount > 0;
    const std::uint32_t total = indexed ? m.indexCount : m.vertexCount;
    if (item.firstIndex >= total)
        return;
    const std::uint32_t count = std::min(item.indexCount ? item.indexCount : total - item.firstIndex, total - item.firstIndex);
    if (item.vertices)
        glVertexArrayVertexBuffer(m.vao, 0, buffers_[item.vertices - 1].id, 0, sizeof(Vertex));
    if (item.quadInstances)
        glVertexArrayBindingDivisor(m.vao, 0, 1);
    if (item.indirect) {
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, buffers_[item.indirect - 1].id);
        glDrawElementsIndirect(m.mode, GL_UNSIGNED_INT, nullptr);
    } else if (item.quadInstances) {
        glDrawElementsInstanced(m.mode, GLsizei(count), GL_UNSIGNED_INT,
                                reinterpret_cast<const void*>(std::uintptr_t(item.firstIndex) * 4),
                                GLsizei(item.quadInstances));
    } else if (indexed)
        glDrawElements(m.mode, GLsizei(count), GL_UNSIGNED_INT,
                       reinterpret_cast<const void*>(std::uintptr_t(item.firstIndex) * 4));
    else
        glDrawArrays(m.mode, GLint(item.firstIndex), GLsizei(count));
    if (item.quadInstances)
        glVertexArrayBindingDivisor(m.vao, 0, 0);
    if (item.vertices)
        glVertexArrayVertexBuffer(m.vao, 0, m.vbo, 0, sizeof(Vertex));
    ++stats_.drawCalls;
    if (!item.indirect)
        stats_.triangles += m.mode == GL_TRIANGLES ? count / 3 * std::max(1u, item.quadInstances)
                          : m.mode == GL_TRIANGLE_STRIP && count >= 3 ? count - 2 : 0;
}

GLuint GlRenderer::beginPassTimer(GpuPass pass)
{
    if (!opts_.profilePasses)
        return 0;
    auto& timer = timers_[queryIndex_];
    const auto first = timer.passes.reserve(pass);
    if (!first)
        return 0;
    glQueryCounter(timer.ids[first], GL_TIMESTAMP);
    return timer.ids[first + 1];
}

void GlRenderer::flushScene()
{
    if (queue_.empty())
        return;
    barrier(); // draws read what compute wrote
    const bool shadow = sceneNeedsShadowMap(scene_, queue_);
    const FrameUBO frame = makeFrameUBO(scene_, shadow);
    glNamedBufferData(frameUbo_, sizeof frame, &frame, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, kUboFrame, frameUbo_);

    const std::size_t stride = (sizeof(DrawUBO) + std::size_t(uboAlign_) - 1) / std::size_t(uboAlign_) * std::size_t(uboAlign_);
    drawData_.assign(stride * queue_.size(), 0);
    for (std::size_t i = 0; i < queue_.size(); ++i) {
        const DrawUBO d = makeDrawUBO(queue_[i]);
        std::memcpy(drawData_.data() + i * stride, &d, sizeof d);
    }
    glNamedBufferData(drawUbo_, GLsizeiptr(drawData_.size()), drawData_.data(), GL_STREAM_DRAW);
    auto bindDraw = [&](std::size_t i) {
        glBindBufferRange(GL_UNIFORM_BUFFER, kUboDraw, drawUbo_, GLintptr(i * stride), sizeof(DrawUBO));
    };

    if (shadow) {
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, kShadowMapSize, kShadowMapSize);
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glUseProgram(shadowProg_);
        const auto beforeShadow = stats_.drawCalls;
        const GLuint shadowEnd = beginPassTimer(GpuPass::shadow);
        for (std::size_t i = 0; i < queue_.size(); ++i) {
            const DrawItem& it = queue_[i];
            if (!castsShadow(it.material))
                continue;
            bindDraw(i);
            bindTexture(kUnitBase, it.material.baseTexture, it.material.anisotropic);
            drawMesh(it);
        }
        endPassTimer(shadowEnd);
        stats_.shadowDrawCalls += stats_.drawCalls - beforeShadow;
        bindMainTarget();
    }

    glEnable(GL_SCISSOR_TEST);
    setScissorRect(viewport_);
    glUseProgram(sceneProg_);
    glBindTextureUnit(kUnitShadow, shadowTex_);
    glEnable(GL_DEPTH_TEST);
    drawOrder(queue_, order_);
    const GLuint sceneEnd = beginPassTimer(GpuPass::scene);
    for (const std::uint32_t i : order_) {
        const DrawItem& it = queue_[i];
        const Material& m = it.material;
        applyBlend(m.blend);
        glDepthFunc(m.depthTest ? GL_LEQUAL : GL_ALWAYS);
        glDepthMask(m.depthWrite && blendWritesDepth(m.blend) ? GL_TRUE : GL_FALSE);
        if (m.cull == CullMode::None)
            glDisable(GL_CULL_FACE);
        else {
            glEnable(GL_CULL_FACE);
            glCullFace(m.cull == CullMode::Back ? GL_BACK : GL_FRONT);
        }
        bindTexture(kUnitBase, m.baseTexture, m.anisotropic);
        bindTexture(kUnitSecond, m.secondTexture, m.anisotropic);
        bindTexture(kUnitEnv, m.envTexture, m.anisotropic);
        bindFieldTexture(kUnitSnowField, m.snowField, boundSnowField_);
        bindFieldTexture(kUnitPowderLight, m.powderLight, boundPowderLight_);
        if (m.groundLight) {
            bindTexture(kUnitGroundLight, m.groundLight, m.anisotropic);
            bindTexture(kUnitGroundNormal, m.groundNormal, m.anisotropic);
        }
        bindDraw(i);
        drawMesh(it);
        meshes_[it.mesh - 1].queued = false;
    }
    endPassTimer(sceneEnd);
    glDepthMask(GL_TRUE);
    queue_.clear();
}

void GlRenderer::flushSprites()
{
    if (spriteBatches_.empty())
        return;
    glNamedBufferData(spriteVbo_, GLsizeiptr(spriteVerts_.size() * sizeof(SpriteVertex)), spriteVerts_.data(),
                      GL_STREAM_DRAW);
    bindMainTarget();
    glViewport(0, 0, width_, height_);
    glEnable(GL_SCISSOR_TEST);
    glScissor(canvasRect_.x, canvasRect_.y, canvasRect_.w, canvasRect_.h);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glUseProgram(spriteProg_);
    glBindVertexArray(spriteVao_);
    glBindBufferBase(GL_UNIFORM_BUFFER, kUboSprite, spriteUbo_);
    float lastAlphaTest = -1.0f;
    const GLuint spritesEnd = beginPassTimer(GpuPass::sprites);
    for (const SpriteBatch& b : spriteBatches_) {
        const float alphaTest = b.blend == BlendMode::AlphaTest ? 1.0f : 0.0f;
        if (alphaTest != lastAlphaTest) {
            const SpritePC pc{glm::vec4(float(width_), float(height_), alphaTest, opts_.uiSharp ? 1.0f : 0.0f)};
            glNamedBufferSubData(spriteUbo_, 0, sizeof pc, &pc);
            lastAlphaTest = alphaTest;
        }
        applyBlend(b.blend);
        bindTexture(kUnitBase, b.texture, false); // the 2D canvas is never anisotropic
        glDrawArrays(GL_TRIANGLES, GLint(b.first), GLsizei(b.count));
        ++stats_.drawCalls;
        stats_.triangles += b.count / 3;
    }
    endPassTimer(spritesEnd);
    stats_.spriteDrawCalls += std::uint32_t(spriteBatches_.size());
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    spriteVerts_.clear();
    spriteBatches_.clear();
}

void GlRenderer::endFrame(FrameSync sync)
{
    if (!inFrame_)
        return;
    flush();
    inFrame_ = false;
    glDisable(GL_SCISSOR_TEST);
    if (msFbo_)
        glBlitNamedFramebuffer(msFbo_, fbo_, 0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    auto& timer = timers_[queryIndex_];
    glQueryCounter(timer.ids[1], GL_TIMESTAMP);
    timer.pending = true;
    timerOpen_ = false;
    frameFences_[frameNumber_++ % kFramesInFlight] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    uploads_.next();
    undrawnUploads_ = 0;
    glFlush(); // swaps of hidden windows may not flush, which would starve the timer queries
    queryIndex_ = (queryIndex_ + 1) % kTimerQueries;
    // Bind the drawable so Mesa revalidates its size after a resize. A named
    // blit alone can leave the window clipped to its previous extent.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    // Only the window framebuffer is bottom-up. Keep readback and shadow textures top-down.
    glBlitNamedFramebuffer(fbo_, 0, 0, 0, width_, height_, 0, height_, width_, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    SDL_GL_SwapWindow(window_);
    if (sync == FrameSync::complete) {
        glFinish();
        if (robust_ && glGetGraphicsResetStatus() != GL_NO_ERROR) {
            lost_ = true;
            return;
        }
    }
    lastStats_ = stats_;
    hasFrame_ = true;
}

bool GlRenderer::readback(std::vector<std::uint8_t>& rgba, int& width, int& height)
{
    if (!hasFrame_)
        return false;
    width = width_;
    height = height_;
    rgba.resize(std::size_t(width_) * height_ * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTextureImage(colorTex_, 0, GL_RGBA, GL_UNSIGNED_BYTE, GLsizei(rgba.size()), rgba.data());
    for (std::size_t i = 3; i < rgba.size(); i += 4)
        rgba[i] = 255;
    return true;
}

void GlRenderer::resize(int, int)
{
    // Targets follow the window's pixel size at the next beginFrame.
}

void GlRenderer::setVsync(bool on)
{
    opts_.vsync = on;
    SDL_GL_SetSwapInterval(on ? 1 : 0);
}

} // namespace

void prepareWindowHints(const InitOptions& opts)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, opts.validation ? SDL_GL_CONTEXT_DEBUG_FLAG : 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
    SDL_GL_SetAttribute(SDL_GL_FRAMEBUFFER_SRGB_CAPABLE, 0);
}

std::unique_ptr<IRenderer> createRenderer(SDL_Window* window, const InitOptions& opts, std::string& error)
{
    auto r = std::make_unique<GlRenderer>(window, opts);
    if (!r->init(error))
        return nullptr;
    return r;
}

std::uint32_t debugMessageCount()
{
    return g_debugMessages.load();
}

} // namespace hr::render::gl
