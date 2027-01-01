// render::Compute on both backends: call order, barriers, ping-pong, two frames in flight, texture copies,
// DrawItem::vertices against CPU vertices, draw counts written by a kernel, compute without and inside frames, and memory that stays put.
// Run under tests/mesa-display.sh; Vulkan runs with the validation layer and its synchronization checks.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <span>
#include <stdexcept>
#include <vector>

#include <malloc.h>

#include "offscreen_renderer.hpp"
#include "render/kernels.h"
#include "render_gl/gl_renderer.h"
#include "render_vk/vk_renderer.h"

namespace hr::render {
std::span<const KernelSource> testKernels(); // tests/kernels, built by hr_embed_kernels
}

namespace {

using namespace hr::render;
using Picture = std::vector<std::uint8_t>;

constexpr int kSide = 64;
constexpr std::uint32_t kRed = 0xFF0000FFu, kGreen = 0xFF00FF00u, kBlue = 0xFFFF0000u, kClear = 0xFF000000u;
constexpr std::array<std::uint32_t, 6> kQuadIndices{0, 1, 2, 0, 2, 3};
std::string api;

void check(bool ok, std::string_view message) {
    if (ok) return;
    std::cerr << api << ": " << message << '\n';
    std::exit(1);
}

template <class F> bool rejected(F&& f) {
    try {
        f();
    } catch (const std::logic_error&) {
        return true;
    }
    return false;
}

// What the AFFINE and PINGPONG kernels do `times` over.
std::uint32_t affine(std::uint32_t value, int times) {
    while (times--) value = value * 3 + 1;
    return value;
}

std::size_t heap_in_use() {
    const auto m = mallinfo2();
    return m.uordblks + m.hblkhd;
}

struct Constants {
    std::array<std::uint32_t, 4> size{}; // count or width, height, blue
    std::array<float, 4> placement{};    // x, y, half extent
};

// Pixel at clip coordinates; rows are top first and clip y points up.
std::uint32_t pixel(const Picture& rgba, std::size_t column, std::size_t row) {
    const auto* p = &rgba[(row * kSide + column) * 4];
    return p[0] | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}
std::uint32_t at(const Picture& rgba, float x, float y) {
    return pixel(rgba, std::size_t((x + 1) / 2 * kSide), std::size_t((1 - y) / 2 * kSide));
}

struct Test {
    IRenderer& renderer;
    Compute& compute;

    explicit Test(IRenderer& r) : renderer(r), compute(*r.compute()) {}

    KernelHandle kernel(std::string_view variant) {
        const auto handle = compute.kernel("compute_test:" + std::string(variant));
        check(handle, "A test kernel did not build");
        return handle;
    }

    void run(KernelHandle kernel, std::initializer_list<BufferHandle> buffers, const Constants& constants,
             std::uint32_t invocations, std::initializer_list<TextureHandle> textures = {}) {
        compute.dispatch(kernel, std::span(buffers.begin(), buffers.size()), std::span(textures.begin(), textures.size()),
                         std::as_bytes(std::span(&constants, 1)), {(invocations + 63) / 64, 1, 1});
    }

    std::vector<std::uint32_t> read(BufferHandle buffer, std::size_t count) {
        std::vector<std::uint32_t> values(count);
        check(compute.readBuffer(buffer, 0, std::as_writable_bytes(std::span(values))), "readBuffer failed");
        return values;
    }

    BufferHandle words(std::size_t count, bool vertices = false) {
        const auto buffer = compute.createBuffer({.bytes = count * 4, .vertices = vertices, .debugName = "test"});
        check(buffer, "createBuffer failed");
        return buffer;
    }

    void upload(BufferHandle buffer, std::span<const std::uint32_t> values, std::size_t first = 0) {
        compute.updateBuffer(buffer, first * 4, std::as_bytes(values));
    }
    void write(BufferHandle buffer, std::size_t index, std::uint32_t value) { upload(buffer, {&value, 1}, index); }

    MeshHandle mesh(std::span<const Vertex> vertices = {}) {
        const auto handle = renderer.createMesh({.vertices = vertices, .indices = kQuadIndices});
        check(handle, "createMesh failed");
        return handle;
    }

    TextureHandle streaming_texture() {
        const std::vector<std::uint8_t> black(kSide * kSide * 4, 0);
        TextureDesc desc;
        desc.width = desc.height = kSide;
        desc.pixels = black;
        desc.generateMips = false;
        desc.streaming = true;
        const auto handle = renderer.createTexture(desc);
        check(handle, "createTexture failed");
        return handle;
    }

    void begin() {
        check(renderer.beginFrame({0, 0, 0, 1}), "beginFrame failed");
        scene();
    }
    void scene() {
        SceneParams params; // identity camera: vertices are in clip space
        params.shadows = false;
        renderer.setScene(params);
    }
    void draw(DrawItem item) {
        item.material.lit = false;
        item.material.cull = CullMode::None;
        renderer.draw(item);
    }
    Picture present(FrameSync sync = FrameSync::complete) {
        renderer.endFrame(sync);
        return picture();
    }
    Picture picture() {
        Picture rgba;
        int width = 0, height = 0;
        check(renderer.readback(rgba, width, height) && width == kSide && height == kSide, "readback failed");
        return rgba;
    }
    Picture frame(const DrawItem& item) {
        begin();
        draw(item);
        return present();
    }
};

// A quad over the whole window showing a texture, one texel per pixel.
struct Screen {
    std::array<Vertex, 4> vertices{};
    DrawItem item;

    Screen(Test& t, TextureHandle texture) {
        const std::array<glm::vec2, 4> corners{{{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}};
        for (unsigned i = 0; i < 4; ++i)
            vertices[i] = {.position = {corners[i], 0.5f}, .uv0 = {(corners[i].x + 1) / 2, (1 - corners[i].y) / 2}};
        item.mesh = t.mesh(vertices);
        item.material.baseTexture = texture;
    }
};

void call_order(Test& t) {
    const auto kernel = t.kernel("AFFINE");
    check(t.kernel("AFFINE") == kernel, "A kernel name must keep its handle");
    check(!t.compute.kernel("compute_test:MISSING"), "A missing kernel must be 0");

    constexpr std::uint32_t count = 200;
    const auto values = t.words(count);
    check(t.read(values, count) == std::vector<std::uint32_t>(count, 0), "A new buffer must be zero-filled");

    std::vector<std::uint32_t> start(count);
    std::iota(start.begin(), start.end(), 0u);
    t.upload(values, start);
    const Constants c{{count}, {}};
    t.run(kernel, {values}, c, count);
    t.compute.barrier();
    t.run(kernel, {values}, c, count);
    t.write(values, 3, 100); // ordered after the dispatches before it, ahead of the one after
    t.run(kernel, {values}, c, count);
    t.write(values, 5, 7); // and a second write to the same words
    t.write(values, 5, 9);
    const auto result = t.read(values, count);
    for (std::uint32_t i = 0; i < count; ++i)
        check(result[i] == (i == 3 ? 301u : i == 5 ? 9u : affine(i, 3)), "Updates and dispatches ran out of order");

    std::array<std::uint32_t, 3> slice{};
    check(t.compute.readBuffer(values, 7 * 4, std::as_writable_bytes(std::span(slice))) && slice[0] == result[7] &&
              slice[2] == result[9],
          "A read at an offset returned other words");
    check(!t.compute.readBuffer(values, (count - 2) * 4, std::as_writable_bytes(std::span(slice))),
          "A read past the end succeeded");
    t.compute.destroyBuffer(values);
}

// Many dependent dispatches, far past what the queue holds without a frame.
void ping_pong(Test& t) {
    constexpr std::uint32_t count = 200;
    constexpr int steps = 5001;
    const auto kernel = t.kernel("PINGPONG");
    const std::array buffers{t.words(count), t.words(count)};
    std::vector<std::uint32_t> start(count);
    std::iota(start.begin(), start.end(), 0u);
    t.upload(buffers[0], start);
    for (int step = 0; step < steps; ++step) {
        t.run(kernel, {buffers[step % 2], buffers[1 - step % 2]}, {{count}, {}}, count);
        t.compute.barrier();
    }
    const auto result = t.read(buffers[1], count);
    for (std::uint32_t i = 0; i < count; ++i) check(result[i] == affine(i, steps), "A ping-pong step was lost");
    t.compute.destroyBuffer(buffers[0]);
    t.compute.destroyBuffer(buffers[1]);
}

// Frames are not waited for, so the next one writes the buffers while the last still computes and draws.
void frames_in_flight(Test& t) {
    constexpr std::uint32_t count = 64;
    constexpr int frames = 40;
    const auto accumulate = t.kernel("AFFINE"), quad = t.kernel("QUAD");
    const auto values = t.words(count), colour = t.words(1), vertices = t.words(4 * 11, true);
    std::vector<std::uint32_t> start(count);
    std::iota(start.begin(), start.end(), 0u);
    t.upload(values, start);
    DrawItem item;
    item.mesh = t.mesh();
    item.vertices = vertices;
    const auto side = [](int frame) { return frame % 2 ? 0.5f : -0.5f; };
    const auto tint = [](int frame) { return frame % 3 ? kGreen : kRed; };
    for (int frame = 0; frame < frames; ++frame) {
        t.write(colour, 0, tint(frame));
        t.run(quad, {colour, vertices}, {{}, {side(frame), 0.5f, 0.25f}}, 4);
        t.run(accumulate, {values}, {{count}, {}}, count);
        t.compute.barrier();
        t.begin();
        t.draw(item);
        t.renderer.endFrame();
    }
    const auto last = t.picture();
    check(at(last, side(frames - 1), 0.5f) == tint(frames - 1) && at(last, side(frames), 0.5f) == kClear,
          "The last frame in flight drew another frame's vertices");
    const auto result = t.read(values, count);
    for (std::uint32_t i = 0; i < count; ++i)
        check(result[i] == affine(i, frames), "Frames in flight lost a write to their shared buffer");

    // Each waited frame shows exactly its own vertices.
    for (int frame = 0; frame < 4; ++frame) {
        t.write(colour, 0, tint(frame));
        t.run(quad, {colour, vertices}, {{}, {side(frame), 0.5f, 0.25f}}, 4);
        t.compute.barrier();
        const auto picture = t.frame(item);
        check(at(picture, side(frame), 0.5f) == tint(frame) && at(picture, side(frame + 1), 0.5f) == kClear,
              "A draw did not use this frame's compute vertices");
    }
    t.renderer.destroyMesh(item.mesh);
    for (const auto buffer : {values, colour, vertices}) t.compute.destroyBuffer(buffer);
}

// Rows painted by a kernel, copied into a streaming texture, then sampled by a kernel and by draws.
void texture_copies(Test& t) {
    constexpr std::uint32_t pixels = kSide * kSide;
    const auto paint = t.kernel("PIXELS"), sample = t.kernel("SAMPLE");
    const auto texture = t.streaming_texture();
    const auto painted = t.words(pixels), sampled = t.words(pixels);
    const Screen screen(t, texture);
    std::array<std::uint32_t, pixels> expected{}; // what the texture should hold
    const auto copy = [&](std::uint32_t blue, std::uint32_t first, std::uint32_t rows) {
        t.run(paint, {painted}, {{kSide, kSide, blue}, {}}, pixels);
        t.compute.barrier();
        t.compute.copyToTexture(painted, first * kSide * 4, texture, first, rows);
        for (std::uint32_t i = first * kSide; i < (first + rows) * kSide; ++i)
            expected[i] = i % kSide | (i / kSide) << 8 | blue << 16 | kClear;
    };
    const auto shown = [&](const Picture& picture) {
        for (std::uint32_t i = 0; i < pixels; ++i)
            if (pixel(picture, i % kSide, i / kSide) != (expected[i] | kClear)) return false;
        return true;
    };

    copy(7, 8, 40);
    t.run(sample, {sampled}, {{kSide, kSide}, {}}, pixels, {texture});
    t.compute.barrier();
    const auto texels = t.read(sampled, pixels);
    check(std::ranges::equal(texels, expected), "A kernel did not sample the copied rows");
    check(shown(t.frame(screen.item)), "A draw did not sample the copied rows");
    copy(9, 0, 8);
    check(shown(t.frame(screen.item)), "A later copy did not reach the next draw");
    t.begin();
    copy(11, 48, 16);
    t.draw(screen.item);
    check(shown(t.present()), "A copy inside a frame did not reach the draw after it");

    t.renderer.destroyMesh(screen.item.mesh);
    t.renderer.destroyTexture(texture);
    t.compute.destroyBuffer(painted);
    t.compute.destroyBuffer(sampled);
}

// Quad instances from a kernel draw the picture their CPU twins draw.
void particles(Test& t) {
    constexpr std::uint32_t count = 16;
    constexpr glm::vec3 placement{0.03125f, -0.03125f, 0.0625f}; // offset x, y, half extent
    std::array<std::uint32_t, count> colours;
    std::array<Vertex, count> twins;
    for (std::uint32_t i = 0; i < count; ++i) {
        colours[i] = kClear | (i * 16 + 15) | (255 - i * 8) << 8 | (i % 5 * 50) << 16;
        const glm::vec2 centre{-0.75f + 0.5f * float(i % 4) + placement.x, -0.75f + 0.5f * float(i / 4) + placement.y};
        twins[i] = {.position = {centre, 0.5f},
                    .normal = {placement.z * float(1 + i % 2), 0, 0},
                    .uv0 = {0, placement.z},
                    .uv1 = {0, 0},
                    .color = colours[i]};
    }
    const auto palette = t.words(count), vertices = t.words(count * 11, true);
    t.upload(palette, colours);
    t.run(t.kernel("INSTANCES"), {palette, vertices}, {{count}, {placement.x, placement.y, placement.z}}, count);
    t.compute.barrier();

    DrawItem cpu, gpu;
    cpu.mesh = t.mesh(twins);
    gpu.mesh = t.mesh();
    cpu.quadInstances = gpu.quadInstances = count;
    gpu.vertices = vertices;
    const auto expected = t.frame(cpu);
    check(at(expected, -0.71875f, -0.78125f) == colours[0] && at(expected, 0.78125f, 0.71875f) == colours[15],
          "The CPU particles are not where the test put them");
    check(t.frame(gpu) == expected, "Compute vertices drew another picture than the same CPU vertices");
    // The mesh's own vertices are back once a draw stops overriding them.
    check(t.frame(cpu) == expected, "An override stayed bound to a later draw");

    t.renderer.destroyMesh(cpu.mesh);
    t.renderer.destroyMesh(gpu.mesh);
    t.compute.destroyBuffer(palette);
    t.compute.destroyBuffer(vertices);
}

void inside_frames(Test& t) {
    const auto quad = t.kernel("QUAD");
    const auto colour = t.words(1), first = t.words(4 * 11, true), second = t.words(4 * 11, true);
    DrawItem item;
    item.mesh = t.mesh();
    const auto place = [&](std::uint32_t tint, BufferHandle into, float x, float y) {
        t.write(colour, 0, tint);
        t.run(quad, {colour, into}, {{}, {x, y, 0.25f}}, 4);
        t.compute.barrier();
    };
    const auto draw = [&](BufferHandle vertices) {
        item.vertices = vertices;
        t.draw(item);
    };

    place(kRed, first, -0.5f, 0.5f);
    t.begin();
    draw(first);
    place(kBlue, second, 0.5f, 0.5f); // between two draws of one pass
    draw(second);
    t.scene();                         // the pass so far is drawn
    place(kGreen, first, -0.5f, -0.5f); // so its vertices may be rewritten
    draw(first);
    const auto picture = t.present();
    check(at(picture, -0.5f, 0.5f) == kRed && at(picture, 0.5f, 0.5f) == kBlue && at(picture, -0.5f, -0.5f) == kGreen &&
              at(picture, 0.5f, -0.5f) == kClear,
          "Compute inside a frame was not ordered with its draws");

    t.begin();
    item.vertices = colour;
    check(rejected([&] { t.renderer.draw(item); }), "A buffer not made for vertices was drawn");
    std::uint32_t word = 0;
    check(rejected([&] { t.compute.readBuffer(colour, 0, std::as_writable_bytes(std::span(&word, 1))); }),
          "readBuffer inside a frame must be rejected");
    t.renderer.endFrame();

    // Buffers destroyed with work still queued for them.
    place(kRed, first, 0, 0);
    for (const auto buffer : {colour, first, second}) t.compute.destroyBuffer(buffer);
    for (int i = 0; i < 3; ++i) {
        t.begin();
        t.renderer.endFrame();
    }
    check(t.renderer.stats().gpuMs < 0 || t.renderer.stats().gpuPassMs[3] >= 0, "The compute pass was not timed");
    t.renderer.destroyMesh(item.mesh);
}

// A minimised window: the simulation keeps recording and no frame is drawn.
void without_frames(Test& t) {
    constexpr std::uint32_t count = 256;
    constexpr int frames = 1000, warmup = 300, steps = 10;
    const auto kernel = t.kernel("AFFINE"), paint = t.kernel("PIXELS");
    const auto texture = t.streaming_texture();
    const auto values = t.words(count), painted = t.words(kSide * kSide);
    std::vector<std::uint32_t> upload(count);
    std::size_t settled = 0;
    for (int frame = 0; frame < frames; ++frame) {
        if (frame == warmup) settled = heap_in_use();
        std::iota(upload.begin(), upload.end(), std::uint32_t(frame));
        t.upload(values, upload);
        for (int step = 0; step < steps; ++step) {
            t.run(kernel, {values}, {{count}, {}}, count);
            t.compute.barrier();
        }
        t.run(paint, {painted}, {{kSide, kSide}, {}}, kSide * kSide);
        t.compute.barrier();
        t.compute.copyToTexture(painted, 0, texture, 0, kSide);
    }
    const auto grown = std::ptrdiff_t(heap_in_use()) - std::ptrdiff_t(settled);
    std::cout << api << ": heap growth over " << frames - warmup << " undrawn frames " << grown / 1024 << " KiB\n";
    check(grown < 256 << 10, "Work recorded without frames kept growing");
    const auto result = t.read(values, count);
    for (std::uint32_t i = 0; i < count; ++i)
        check(result[i] == affine(frames - 1 + i, steps), "Work recorded without frames was lost");
    t.renderer.destroyTexture(texture);
    t.compute.destroyBuffer(values);
    t.compute.destroyBuffer(painted);
}

// A thousand frames of the same work before and inside each frame.
void steady_memory(Test& t) {
    constexpr std::uint32_t count = 4096, pixels = kSide * kSide;
    constexpr int warmup = 200, frames = 1000;
    const auto accumulate = t.kernel("AFFINE"), paint = t.kernel("PIXELS"), quad = t.kernel("QUAD");
    const auto texture = t.streaming_texture();
    const auto values = t.words(count), painted = t.words(pixels), colour = t.words(1),
               vertices = t.words(4 * 11, true);
    const Screen screen(t, texture);
    DrawItem item;
    item.mesh = t.mesh();
    item.vertices = vertices;
    const std::vector<std::uint32_t> upload(count, 1);
    std::size_t settled = 0;
    RendererProfile before;
    for (int frame = 0; frame < warmup + frames; ++frame) {
        if (frame == warmup) {
            settled = heap_in_use();
            before = t.renderer.profile();
        }
        t.upload(values, upload);
        t.write(colour, 0, kRed);
        t.run(quad, {colour, vertices}, {{}, {0, 0, 0.25f}}, 4);
        t.run(accumulate, {values}, {{count}, {}}, count);
        t.compute.barrier();
        t.run(paint, {painted}, {{kSide, kSide, std::uint32_t(frame % 256)}, {}}, pixels);
        t.compute.barrier();
        t.compute.copyToTexture(painted, 0, texture, 0, kSide);
        t.begin();
        t.draw(screen.item);
        t.run(accumulate, {values}, {{count}, {}}, count); // inside the frame
        t.compute.barrier();
        t.draw(item);
        t.renderer.endFrame();
    }
    const auto grown = std::ptrdiff_t(heap_in_use()) - std::ptrdiff_t(settled);
    const auto after = t.renderer.profile();
    const auto device = after.deviceHeapUsageBytes - before.deviceHeapUsageBytes;
    std::cout << api << ": heap growth over " << frames << " frames " << grown / 1024 << " KiB, device memory "
              << device / 1024 << " KiB\n";
    check(grown < 256 << 10, "Host memory grows with the frames");
    check(device < 32 << 20, "Device memory grows with the frames");
    check(after.bufferCreates == before.bufferCreates && after.pipelineBuilds == before.pipelineBuilds &&
              after.shaderBuilds == before.shaderBuilds,
          "A steady frame built new objects");
    const auto picture = t.picture();
    check(at(picture, 0, 0) == kRed, "The last frame lost its compute quad");
    check(pixel(picture, 3, 5) == (3u | 5u << 8 | std::uint32_t((warmup + frames - 1) % 256) << 16 | kClear),
          "The last frame shows an older texture copy");
    check(t.read(values, 1)[0] == affine(1, 2), "The last frame's dispatches did not follow its update");
    t.renderer.destroyMesh(screen.item.mesh);
    t.renderer.destroyMesh(item.mesh);
    t.renderer.destroyTexture(texture);
    for (const auto buffer : {values, painted, colour, vertices}) t.compute.destroyBuffer(buffer);
}

// DrawItem::indirect: a kernel's count decides what a draw shows, inside and
// outside frames and with frames in flight.
void indirect_draws(Test& t) {
    constexpr std::uint32_t count = 16;
    std::array<std::uint32_t, count> colours;
    std::array<Vertex, count> twins;
    for (std::uint32_t i = 0; i < count; ++i) {
        colours[i] = kClear | (i * 16 + 15) | (255 - i * 8) << 8;
        twins[i] = {.position = {-0.75f + 0.5f * float(i % 4), -0.75f + 0.5f * float(i / 4), 0.5f},
                    .normal = {0.0625f * float(1 + i % 2), 0, 0},
                    .uv0 = {0, 0.0625f},
                    .uv1 = {0, 0},
                    .color = colours[i]};
    }
    const auto palette = t.words(count), vertices = t.words(count * 11, true);
    t.upload(palette, colours);
    t.run(t.kernel("INSTANCES"), {palette, vertices}, {{count}, {0, 0, 0.0625f}}, count);
    t.compute.barrier();

    const auto command_buffer = [&](std::array<std::uint32_t, 5> words) {
        const auto buffer = t.compute.createBuffer(
            {.bytes = sizeof(words), .data = std::as_bytes(std::span(words)), .indirect = true, .debugName = "test"});
        check(buffer, "createBuffer failed");
        return buffer;
    };
    const auto kernel = t.kernel("COMMAND");
    const auto set = [&](BufferHandle command, std::uint32_t word, std::uint32_t value) {
        t.run(kernel, {command}, {{word, value}, {}}, 1);
        t.compute.barrier();
    };

    DrawItem cpu, gpu;
    cpu.mesh = t.mesh(twins);
    gpu.mesh = t.mesh();
    cpu.quadInstances = gpu.quadInstances = count;
    gpu.vertices = vertices;
    gpu.indirect = command_buffer({6, 0, 0, 0, 0});
    const auto expected = [&](std::uint32_t instances) {
        cpu.quadInstances = instances;
        t.begin();
        if (instances) t.draw(cpu);
        return t.present();
    };
    for (const std::uint32_t instances : {5u, 0u, count}) {
        const auto picture = expected(instances);
        set(gpu.indirect, 1, instances);
        check(t.frame(gpu) == picture, "An instance count from a kernel drew another picture");
        const auto stats = t.renderer.stats();
        check(stats.drawCalls == 1 && stats.triangles == 0, "An indirect draw was counted with made-up triangles");
    }
    for (int frame = 0; frame < 8; ++frame) {
        t.begin();
        set(gpu.indirect, 1, std::uint32_t(frame % 5 + 1)); // inside the frame, the last one in flight
        t.draw(gpu);
        t.renderer.endFrame();
    }
    check(t.picture() == expected(3), "Frames in flight drew with another frame's count");

    // An index count, as for meshes compacted by a kernel: the first of two quads.
    const std::array<Vertex, 8> two{{{.position = {-0.9f, 0.9f, 0.5f}}, {.position = {-0.1f, 0.9f, 0.5f}},
                                     {.position = {-0.1f, 0.1f, 0.5f}}, {.position = {-0.9f, 0.1f, 0.5f}},
                                     {.position = {0.1f, -0.1f, 0.5f}}, {.position = {0.9f, -0.1f, 0.5f}},
                                     {.position = {0.9f, -0.9f, 0.5f}}, {.position = {0.1f, -0.9f, 0.5f}}}};
    const std::array<std::uint32_t, 12> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    DrawItem whole, part;
    whole.mesh = part.mesh = t.renderer.createMesh({.vertices = two, .indices = indices});
    check(whole.mesh, "createMesh failed");
    whole.indexCount = 6;
    part.indirect = command_buffer({0, 1, 0, 0, 0});
    set(part.indirect, 0, 6);
    const auto first = t.frame(whole);
    check(at(first, -0.5f, 0.5f) != kClear && at(first, 0.5f, -0.5f) == kClear, "The first quad is not drawn alone");
    check(t.frame(part) == first, "An index count from a kernel drew another picture");

    DrawItem wrong = part;
    wrong.indirect = vertices; // not created for commands
    t.begin();
    check(rejected([&] { t.draw(wrong); }), "A buffer not made for commands was accepted");
    t.present();

    for (const auto mesh : {cpu.mesh, gpu.mesh, whole.mesh}) t.renderer.destroyMesh(mesh);
    for (const auto buffer : {palette, vertices, gpu.indirect, part.indirect}) t.compute.destroyBuffer(buffer);
}

} // namespace

int main() {
    // Read by the Khronos validation layer when the Vulkan instance is created. Without the second setting it
    // does not follow what shaders read and write.
    setenv("VK_LAYER_VALIDATE_SYNC", "1", 1);
    setenv("VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC", "1", 1);
    addKernels(testKernels());
    for (const auto backend : {Backend::OpenGL, Backend::Vulkan}) {
        for (const int samples : {1, 4}) {
            api = std::string(backendName(backend)) + " " + std::to_string(samples) + "x";
            InitOptions options{.validation = true, .msaaSamples = samples, .profilePasses = true};
            const auto renderer = offscreen_renderer(backend, kSide, options);
            if (!renderer) return 77;
            check(renderer->compute(), "No compute");
            Test test(*renderer);
            call_order(test);
            ping_pong(test);
            frames_in_flight(test);
            texture_copies(test);
            particles(test);
            indirect_draws(test);
            inside_frames(test);
            check(renderer->profile().bufferUploadBytes > 0, "Compute uploads were not counted");
            std::cout << api << " (" << renderer->capabilities().deviceName << "): ok\n";
        }
        // Without the layers, whose own allocations would hide ours.
        api = std::string(backendName(backend)) + " memory";
        const auto renderer = offscreen_renderer(backend, kSide, {});
        if (!renderer) return 77;
        Test test(*renderer);
        without_frames(test);
        steady_memory(test);
    }
    api = "validation";
    check(vk::validationMessageCount() == 0, "Vulkan validation reported messages");
    check(gl::debugMessageCount() == 0, "OpenGL debug output reported errors");
    std::cout << "compute: ok\n";
}
