#pragma once

// Byte-level packet (de)serialization. Little-endian, no padding, no
// allocation beyond the caller-owned output buffer (which is reused).
//
// ByteReader never trusts its input: any read past the end flips it into a
// failed state and returns zeros from then on. Decoders read everything and
// check ok() once at the end, then drop the packet if it failed.

#include "core/math.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace td::net {

class ByteWriter {
public:
    // Clears `buf` (keeping its capacity) and appends to it.
    explicit ByteWriter(std::vector<std::byte>& buf) noexcept : buf_(buf) { buf_.clear(); }

    void u8(std::uint8_t v) { buf_.push_back(static_cast<std::byte>(v)); }
    void u16(std::uint16_t v) { put<2>(v); }
    void u32(std::uint32_t v) { put<4>(v); }
    void u64(std::uint64_t v) { put<8>(v); }
    void i8(std::int8_t v) { u8(static_cast<std::uint8_t>(v)); }
    void i16(std::int16_t v) { u16(static_cast<std::uint16_t>(v)); }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void f32(float v) { u32(std::bit_cast<std::uint32_t>(v)); }
    void vec2(Vec2 v) {
        f32(v.x);
        f32(v.y);
    }
    // Length-prefixed (u8), truncated to maxLen bytes.
    void str(std::string_view s, std::size_t maxLen = 255) {
        const std::size_t n = std::min({s.size(), maxLen, std::size_t{255}});
        u8(static_cast<std::uint8_t>(n));
        for (std::size_t i = 0; i < n; ++i) u8(static_cast<std::uint8_t>(s[i]));
    }

    std::size_t size() const noexcept { return buf_.size(); }
    // Overwrites a u16 written earlier (for counts known only after writing items).
    void patchU16(std::size_t offset, std::uint16_t v) noexcept {
        buf_[offset] = static_cast<std::byte>(v & 0xffu);
        buf_[offset + 1] = static_cast<std::byte>(v >> 8u);
    }
    std::span<const std::byte> bytes() const noexcept { return buf_; }

private:
    template <int N, typename T>
    void put(T v) {
        const auto u = static_cast<std::uint64_t>(v);
        for (unsigned i = 0; i < static_cast<unsigned>(N); ++i) buf_.push_back(static_cast<std::byte>((u >> (i * 8u)) & 0xffu));
    }
    std::vector<std::byte>& buf_;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const std::byte> data) noexcept : data_(data) {}

    std::uint8_t u8() noexcept {
        if (pos_ + 1 > data_.size()) return fail();
        return static_cast<std::uint8_t>(data_[pos_++]);
    }
    std::uint16_t u16() noexcept { return static_cast<std::uint16_t>(get<2>()); }
    std::uint32_t u32() noexcept { return static_cast<std::uint32_t>(get<4>()); }
    std::uint64_t u64() noexcept { return get<8>(); }
    std::int8_t i8() noexcept { return static_cast<std::int8_t>(u8()); }
    std::int16_t i16() noexcept { return static_cast<std::int16_t>(u16()); }
    std::int32_t i32() noexcept { return static_cast<std::int32_t>(u32()); }
    // Non-finite floats are rejected: nothing downstream has to defend against NaN.
    float f32() noexcept {
        const float f = std::bit_cast<float>(u32());
        if (!std::isfinite(f)) {
            ok_ = false;
            return 0.0f;
        }
        return f;
    }
    Vec2 vec2() noexcept {
        const float x = f32();
        return {x, f32()};
    }
    // Copies at most out.size() bytes; returns the length actually stored.
    std::size_t str(std::span<char> out) noexcept {
        const std::size_t n = u8();
        if (pos_ + n > data_.size()) {
            ok_ = false;
            return 0;
        }
        const std::size_t keep = std::min(n, out.size());
        for (std::size_t i = 0; i < keep; ++i) out[i] = static_cast<char>(data_[pos_ + i]);
        pos_ += n;
        return keep;
    }

    bool ok() const noexcept { return ok_; }
    bool atEnd() const noexcept { return pos_ == data_.size(); }
    std::size_t remaining() const noexcept { return ok_ ? data_.size() - pos_ : 0; }
    void invalidate() noexcept { ok_ = false; }

private:
    std::uint8_t fail() noexcept {
        ok_ = false;
        pos_ = data_.size();
        return 0;
    }
    template <int N>
    std::uint64_t get() noexcept {
        if (pos_ + N > data_.size()) {
            fail();
            return 0;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < N; ++i) v |= static_cast<std::uint64_t>(data_[pos_ + static_cast<std::size_t>(i)]) << (i * 8);
        pos_ += N;
        return v;
    }

    std::span<const std::byte> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

// ---- Quantization -----------------------------------------------------------
// Deterministic both ways: the client quantizes its own input before predicting
// with it, so prediction and server consume bit-identical values.

inline constexpr float kPosScale = 16.0f; // 1/16 px steps, 4096 px range

inline std::uint16_t quantizePos(float v) noexcept {
    return static_cast<std::uint16_t>(std::lround(std::clamp(v, 0.0f, 65535.0f / kPosScale) * kPosScale));
}
inline float dequantizePos(std::uint16_t q) noexcept { return static_cast<float>(q) / kPosScale; }

inline constexpr float kTwoPi = 6.28318530717958647692f;

inline std::uint16_t quantizeAngle(float a) noexcept {
    float t = a / kTwoPi;
    t -= std::floor(t);
    return static_cast<std::uint16_t>(static_cast<std::uint32_t>(std::lround(t * 65536.0f)) & 0xffffu);
}
// Result in [-pi, pi).
inline float dequantizeAngle(std::uint16_t q) noexcept {
    return static_cast<float>(static_cast<std::int16_t>(q)) * (kTwoPi / 65536.0f);
}

inline std::int8_t quantizeAxis(float v) noexcept {
    return static_cast<std::int8_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f));
}
inline float dequantizeAxis(std::int8_t q) noexcept { return static_cast<float>(q) / 127.0f; }

inline std::uint8_t quantizeUnit(float v) noexcept {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}
inline float dequantizeUnit(std::uint8_t q) noexcept { return static_cast<float>(q) / 255.0f; }

} // namespace td::net
