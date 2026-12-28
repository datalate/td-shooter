#include "gpu/renderer.hpp"

#include "gpu/shader.hpp"

#include <algorithm>
#include <cmath>

namespace td::gpu {

namespace {

constexpr std::uint32_t kMaxSprites = 32768;
constexpr std::uint32_t kMaxVisibilityVertices = 3 * 8192;

// Hidden areas: keep this much saturation, then multiply by this tint.
constexpr float kFogTint[4] = {0.32f, 0.33f, 0.37f, 0.3f};

// Column-major orthographic projection mapping [l,r]x[t,b] to clip space (y-up).
void ortho(float (&m)[16], float l, float t, float r, float b) noexcept {
    std::fill(std::begin(m), std::end(m), 0.0f);
    m[0] = 2.0f / (r - l);
    m[5] = 2.0f / (t - b);
    m[10] = 1.0f;
    m[12] = -(r + l) / (r - l);
    m[13] = -(t + b) / (t - b);
    m[15] = 1.0f;
}

PipelineHandle createSpritePipeline(SDL_GPUDevice* device, SDL_GPUShader* vs, SDL_GPUShader* fs,
                                    SDL_GPUTextureFormat format) {
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state.enable_blend = true;
    // Straight (non-premultiplied) alpha.
    target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state = SpriteBatch::vertexInputState();
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    return {device, SDL_CreateGPUGraphicsPipeline(device, &info)};
}

} // namespace

bool Renderer::init(GpuDevice& gpu, int virtualWidth, int virtualHeight) {
    gpu_ = &gpu;
    device_ = gpu.device();
    virtualW_ = virtualWidth;
    virtualH_ = virtualHeight;
    camera_.viewSize = {static_cast<float>(virtualWidth), static_cast<float>(virtualHeight)};

    if (!batch_.init(device_, kMaxSprites)) return false;
    if (!visibility_.init(device_, kMaxVisibilityVertices)) return false;
    if (!createSceneTargets()) return false;
    if (!createPipelines()) return false;

    SDL_GPUSamplerCreateInfo s{};
    s.min_filter = SDL_GPU_FILTER_NEAREST;
    s.mag_filter = SDL_GPU_FILTER_NEAREST;
    s.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    s.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    s.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    s.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    nearest_ = SamplerHandle{device_, SDL_CreateGPUSampler(device_, &s)};

    atlas_ = loadTexture(device_, "sprites/atlas.png");
    return nearest_ && atlas_;
}

bool Renderer::createSceneTargets() {
    // Render the scene in the swapchain's format when possible so one sprite
    // pipeline serves both passes; RGBA8 is the universal fallback.
    sceneFormat_ = gpu_->swapchainFormat();
    constexpr auto usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    if (!SDL_GPUTextureSupportsFormat(device_, sceneFormat_, SDL_GPU_TEXTURETYPE_2D, usage))
        sceneFormat_ = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = sceneFormat_;
    info.usage = usage;
    // +1 px margin so the sub-pixel shift never samples past the edge.
    info.width = static_cast<Uint32>(virtualW_ + 1);
    info.height = static_cast<Uint32>(virtualH_ + 1);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    // All four share size and format (they're tiny), so the sprite and fill
    // pipelines can target any of them.
    scene_ = TextureHandle{device_, SDL_CreateGPUTexture(device_, &info)};
    actors_ = TextureHandle{device_, SDL_CreateGPUTexture(device_, &info)};
    focusTarget_ = TextureHandle{device_, SDL_CreateGPUTexture(device_, &info)};
    mask_ = TextureHandle{device_, SDL_CreateGPUTexture(device_, &info)};
    if (!scene_ || !actors_ || !focusTarget_ || !mask_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Scene targets: %s", SDL_GetError());
        return false;
    }
    return true;
}

bool Renderer::createPipelines() {
    const ShaderHandle spriteVs = loadShader(device_, {"sprite.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const ShaderHandle spriteFs = loadShader(device_, {"sprite.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0});
    const ShaderHandle presentVs = loadShader(device_, {"present.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const ShaderHandle presentFs = loadShader(device_, {"present.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1});
    const ShaderHandle fillVs = loadShader(device_, {"fill.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const ShaderHandle fillFs = loadShader(device_, {"fill.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (!spriteVs || !spriteFs || !presentVs || !presentFs || !fillVs || !fillFs) return false;

    const SDL_GPUTextureFormat swapFormat = gpu_->swapchainFormat();
    spriteScenePipeline_ = createSpritePipeline(device_, spriteVs.get(), spriteFs.get(), sceneFormat_);
    spriteSwapPipeline_ = createSpritePipeline(device_, spriteVs.get(), spriteFs.get(), swapFormat);

    SDL_GPUColorTargetDescription target{};
    target.format = swapFormat;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = presentVs.get();
    info.fragment_shader = presentFs.get();
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    presentPipeline_ = PipelineHandle{device_, SDL_CreateGPUGraphicsPipeline(device_, &info)};

    SDL_GPUColorTargetDescription maskTarget{};
    maskTarget.format = sceneFormat_;
    SDL_GPUGraphicsPipelineCreateInfo fill{};
    fill.vertex_shader = fillVs.get();
    fill.fragment_shader = fillFs.get();
    fill.vertex_input_state = TriangleBatch::vertexInputState();
    fill.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    fill.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    fill.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    fill.target_info.color_target_descriptions = &maskTarget;
    fill.target_info.num_color_targets = 1;
    fillPipeline_ = PipelineHandle{device_, SDL_CreateGPUGraphicsPipeline(device_, &fill)};

    if (!spriteScenePipeline_ || !spriteSwapPipeline_ || !presentPipeline_ || !fillPipeline_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Pipeline creation: %s", SDL_GetError());
        return false;
    }
    return true; // shaders are released here; pipelines keep what they need
}

Renderer::~Renderer() {
    // Quitting mid-frame: a command buffer holding a swapchain image can't be
    // cancelled, so submit it (it draws nothing).
    if (frameCmd_) SDL_SubmitGPUCommandBuffer(frameCmd_);
}

void Renderer::beginFrame() {
    if (frameCmd_) SDL_SubmitGPUCommandBuffer(frameCmd_); // render() was skipped
    frameCmd_ = nullptr;
    frameSwapchain_ = nullptr;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_AcquireGPUCommandBuffer: %s", SDL_GetError());
        return;
    }
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 swapW = 0, swapH = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, gpu_->window(), &swapchain, &swapW, &swapH)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Acquire swapchain: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return;
    }
    if (!swapchain) { // minimized or not ready
        SDL_SubmitGPUCommandBuffer(cmd);
        return;
    }
    frameCmd_ = cmd;
    frameSwapchain_ = swapchain;
    updateLetterbox(swapW, swapH);
}

void Renderer::updateLetterbox(Uint32 swapW, Uint32 swapH) noexcept {
    const int sx = static_cast<int>(swapW) / virtualW_;
    const int sy = static_cast<int>(swapH) / virtualH_;
    letterbox_.scale = std::max(1, std::min(sx, sy));
    letterbox_.w = static_cast<float>(virtualW_ * letterbox_.scale);
    letterbox_.h = static_cast<float>(virtualH_ * letterbox_.scale);
    // Floor the offsets so virtual pixels land exactly on physical pixels.
    letterbox_.x = static_cast<float>((static_cast<int>(swapW) - virtualW_ * letterbox_.scale) / 2);
    letterbox_.y = static_cast<float>((static_cast<int>(swapH) - virtualH_ * letterbox_.scale) / 2);
}

Vec2 Renderer::windowToVirtual(Vec2 windowPos) const noexcept {
    const float density = SDL_GetWindowPixelDensity(gpu_->window());
    const float s = static_cast<float>(letterbox_.scale);
    return {(windowPos.x * density - letterbox_.x) / s, (windowPos.y * density - letterbox_.y) / s};
}

void Renderer::render() {
    SDL_GPUCommandBuffer* cmd = frameCmd_;
    SDL_GPUTexture* swapchain = frameSwapchain_;
    frameCmd_ = nullptr;
    frameSwapchain_ = nullptr;
    if (!cmd) return; // no swapchain image this frame

    if (bareFrames_) { // --bare-frames: clear the swapchain and present, nothing else
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = SDL_FColor{0.15f, 0.15f, 0.18f, 1.0f};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &target, 1, nullptr));
        SDL_SubmitGPUCommandBuffer(cmd);
        return;
    }

    batch_.upload(cmd);
    if (fogEnabled_) visibility_.upload(cmd);

    const Vec2 origin = camera_.snappedTopLeft();
    float viewProj[16];
    ortho(viewProj, origin.x, origin.y, origin.x + static_cast<float>(virtualW_ + 1),
          origin.y + static_cast<float>(virtualH_ + 1));

    // Focus grid: the camera shifted by the focus point's rounding error, so
    // roundVec(focus_) maps exactly onto focus_ once composited.
    const Vec2 focusErr = focus_ - Vec2{std::round(focus_.x), std::round(focus_.y)};
    const Camera focusCam{camera_.position - focusErr, camera_.viewSize};
    const Vec2 focusOrigin = focusCam.snappedTopLeft();
    float focusProj[16];
    ortho(focusProj, focusOrigin.x, focusOrigin.y, focusOrigin.x + static_cast<float>(virtualW_ + 1),
          focusOrigin.y + static_cast<float>(virtualH_ + 1));

    auto beginLowRes = [&](SDL_GPUTexture* texture, SDL_FColor clear) {
        SDL_GPUColorTargetInfo target{};
        target.texture = texture;
        target.clear_color = clear;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        return SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    };

    // Pass 1a: world -> low-res scene.
    {
        SDL_GPURenderPass* pass = beginLowRes(scene_.get(), clearColor_);
        SDL_BindGPUGraphicsPipeline(pass, spriteScenePipeline_.get());
        batch_.render(cmd, pass, Layer::World, nearest_.get(), viewProj);
        SDL_EndGPURenderPass(pass);
    }
    // Pass 1b: actors -> transparent target. Straight-alpha blending onto
    // transparent black leaves premultiplied colour, which the composite expects.
    {
        SDL_GPURenderPass* pass = beginLowRes(actors_.get(), SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f});
        SDL_BindGPUGraphicsPipeline(pass, spriteScenePipeline_.get());
        batch_.render(cmd, pass, Layer::Actors, nearest_.get(), viewProj);
        SDL_EndGPURenderPass(pass);
    }
    // Pass 1c: focus (local player) -> its own transparent target and grid.
    {
        SDL_GPURenderPass* pass = beginLowRes(focusTarget_.get(), SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f});
        SDL_BindGPUGraphicsPipeline(pass, spriteScenePipeline_.get());
        batch_.render(cmd, pass, Layer::Focus, nearest_.get(), focusProj);
        SDL_EndGPURenderPass(pass);
    }
    // Pass 1d: visibility mask (all visible when fog is off).
    {
        const float m = fogEnabled_ ? 0.0f : 1.0f;
        SDL_GPURenderPass* pass = beginLowRes(mask_.get(), SDL_FColor{m, m, m, 1.0f});
        if (fogEnabled_) {
            SDL_BindGPUGraphicsPipeline(pass, fillPipeline_.get());
            visibility_.render(cmd, pass, viewProj);
        }
        SDL_EndGPURenderPass(pass);
    }

    // Pass 2: upscale scene + UI -> swapchain.
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);

        const SDL_GPUViewport vp{letterbox_.x, letterbox_.y, letterbox_.w, letterbox_.h, 0.0f, 1.0f};
        SDL_SetGPUViewport(pass, &vp);

        const Vec2 sub = camera_.subPixel();
        const float texW = static_cast<float>(virtualW_ + 1);
        const float texH = static_cast<float>(virtualH_ + 1);
        const Vec2 focusSub = focusCam.subPixel();
        const float uniforms[12] = {sub.x / texW, sub.y / texH, static_cast<float>(virtualW_) / texW,
                                    static_cast<float>(virtualH_) / texH,
                                    kFogTint[0], kFogTint[1], kFogTint[2], kFogTint[3],
                                    focusSub.x / texW, focusSub.y / texH, 0.0f, 0.0f};
        SDL_BindGPUGraphicsPipeline(pass, presentPipeline_.get());
        SDL_PushGPUFragmentUniformData(cmd, 0, uniforms, sizeof(uniforms));
        const SDL_GPUTextureSamplerBinding tsb[4]{{scene_.get(), nearest_.get()},
                                                  {actors_.get(), nearest_.get()},
                                                  {focusTarget_.get(), nearest_.get()},
                                                  {mask_.get(), nearest_.get()}};
        SDL_BindGPUFragmentSamplers(pass, 0, tsb, 4);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

        float uiProj[16];
        ortho(uiProj, 0.0f, 0.0f, static_cast<float>(virtualW_), static_cast<float>(virtualH_));
        SDL_BindGPUGraphicsPipeline(pass, spriteSwapPipeline_.get());
        batch_.render(cmd, pass, Layer::Ui, nearest_.get(), uiProj);
        SDL_EndGPURenderPass(pass);
    }

    SDL_SubmitGPUCommandBuffer(cmd);
}

} // namespace td::gpu
