#pragma once

#include "core/math.hpp"
#include "gpu/camera.hpp"
#include "gpu/gpu_device.hpp"
#include "gpu/handles.hpp"
#include "gpu/sprite_batch.hpp"
#include "gpu/texture.hpp"
#include "gpu/triangle_batch.hpp"

namespace td::gpu {

struct Letterbox {
    float x = 0, y = 0, w = 0, h = 0; // swapchain pixels
    int scale = 1;
};

// Pixel-perfect 2D renderer:
//   1. World layer -> low-res scene target (virtual resolution + 1px margin).
//      Actors layer -> a matching transparent target (Focus layer -> another, on
//      its own sub-pixel grid; see setFocus()); fog-of-war visibility
//      triangles -> a matching mask target.
//   2. Layers composited (fog darkens the scene and hides actors) and upscaled to the swapchain by an integer factor, letterboxed, shifted
//      by the camera's sub-pixel offset.
//   3. UI layer drawn on top at virtual resolution (always pixel-aligned).
class Renderer {
public:
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer(); // submits a frame left open by beginFrame()

    bool init(GpuDevice& gpu, int virtualWidth, int virtualHeight);

    // Starts a frame: waits for a frame-in-flight slot and acquires the swapchain
    // image. Every blocking wait (the GPU fence and, on Metal, the vsync wait for
    // a free drawable) happens here, so call it at the start of a frame *before*
    // sampling input to minimise input-to-photon latency. render() finishes it.
    // Don't change swapchain parameters (vsync) between the two.
    void beginFrame();

    SpriteBatch& batch() noexcept { return batch_; }
    SDL_GPUTexture* atlas() const noexcept { return atlas_.get(); }
    Camera& camera() noexcept { return camera_; }
    const Camera& camera() const noexcept { return camera_; }
    Vec2 virtualSize() const noexcept { return camera_.viewSize; }

    // Window coordinates (as reported by SDL mouse events) -> virtual pixels.
    Vec2 windowToVirtual(Vec2 windowPos) const noexcept;

    void setClearColor(SDL_FColor c) noexcept { clearColor_ = c; }

    // Fog of war: world-space triangles of the visible area, rebuilt per frame.
    // With fog disabled everything counts as visible.
    TriangleBatch& visibility() noexcept { return visibility_; }
    void setFogEnabled(bool on) noexcept { fogEnabled_ = on; }
    // Diagnostic: render() only clears and presents the swapchain (no GPU work).
    void setBareFrames(bool on) noexcept { bareFrames_ = on; }

    // Layer::Focus is rendered on its own low-res grid, offset so that a sprite
    // drawn at roundVec(p) lands exactly at the world point `p` on screen. With
    // one shared grid the followed player snaps to whole world pixels while the
    // camera scrolls sub-pixel, so it wobbles by up to half a virtual pixel per
    // frame; on its own grid it glides with the camera.
    void setFocus(Vec2 p) noexcept { focus_ = p; }

    // Uploads the batch, renders all passes and submits the frame begun by
    // beginFrame() (nothing is drawn if it had no swapchain image).
    void render();

private:
    bool createSceneTargets();
    bool createPipelines();
    void updateLetterbox(Uint32 swapW, Uint32 swapH) noexcept;

    GpuDevice* gpu_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    int virtualW_ = 0;
    int virtualH_ = 0;

    Camera camera_;
    SpriteBatch batch_;
    Texture atlas_;
    TriangleBatch visibility_;
    TextureHandle scene_;
    TextureHandle actors_;
    TextureHandle focusTarget_;
    TextureHandle mask_;
    SDL_GPUTextureFormat sceneFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    SamplerHandle nearest_;
    PipelineHandle spriteScenePipeline_; // targets scene format
    PipelineHandle spriteSwapPipeline_;  // targets swapchain format
    PipelineHandle fillPipeline_; // visibility triangles -> mask
    PipelineHandle presentPipeline_;
    bool fogEnabled_ = false;
    bool bareFrames_ = false;
    // The open frame between beginFrame() and render().
    SDL_GPUCommandBuffer* frameCmd_ = nullptr;
    SDL_GPUTexture* frameSwapchain_ = nullptr;
    Vec2 focus_{};
    Letterbox letterbox_;
    SDL_FColor clearColor_{0.04f, 0.04f, 0.04f, 1.0f};
};

} // namespace td::gpu
