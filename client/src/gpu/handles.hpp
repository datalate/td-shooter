#pragma once

#include <SDL3/SDL.h>

#include <utility>

namespace td::gpu {

// Move-only RAII owner for SDL_GPU objects, which are released through the device.
template <typename T, auto Release>
class Handle {
public:
    Handle() = default;
    Handle(SDL_GPUDevice* device, T* ptr) noexcept : device_(device), ptr_(ptr) {}
    ~Handle() { reset(); }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& o) noexcept
        : device_(std::exchange(o.device_, nullptr)), ptr_(std::exchange(o.ptr_, nullptr)) {}
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) {
            reset();
            device_ = std::exchange(o.device_, nullptr);
            ptr_ = std::exchange(o.ptr_, nullptr);
        }
        return *this;
    }

    void reset() noexcept {
        if (ptr_) Release(device_, ptr_);
        ptr_ = nullptr;
    }

    T* get() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    SDL_GPUDevice* device_ = nullptr;
    T* ptr_ = nullptr;
};

using TextureHandle = Handle<SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using SamplerHandle = Handle<SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using BufferHandle = Handle<SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using TransferBufferHandle = Handle<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using ShaderHandle = Handle<SDL_GPUShader, SDL_ReleaseGPUShader>;
using PipelineHandle = Handle<SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;

} // namespace td::gpu
