#include "sentinel/upstream/sha256.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#if defined(__ARM_FEATURE_CRYPTO) && (!defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#include <arm_neon.h>
#define SENTINEL_HAS_ARM_SHA256 1
#else
#define SENTINEL_HAS_ARM_SHA256 0
#endif

namespace sentinel {

namespace {

constexpr std::array<std::uint32_t, 64> kSha256K{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U,
};

#if !SENTINEL_HAS_ARM_SHA256
constexpr std::uint32_t rotr32(std::uint32_t x, unsigned int n) noexcept {
    return (x >> n) | (x << (32U - n));
}
#endif

void sha256_transform(std::array<std::uint32_t, 8>& state, const std::uint8_t block[64]) noexcept {
#if SENTINEL_HAS_ARM_SHA256
    uint32x4_t s0 = vld1q_u32(state.data());
    uint32x4_t s1 = vld1q_u32(state.data() + 4U);
    const uint32x4_t init_s0 = s0;
    const uint32x4_t init_s1 = s1;

    uint32x4_t msg0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 0U)));
    uint32x4_t msg1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 16U)));
    uint32x4_t msg2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 32U)));
    uint32x4_t msg3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 48U)));

    auto round4 = [&](uint32x4_t msg, std::size_t k_off) noexcept {
        const uint32x4_t tmp = vaddq_u32(msg, vld1q_u32(kSha256K.data() + k_off));
        const uint32x4_t prev_s0 = s0;
        s0 = vsha256hq_u32(s0, s1, tmp);
        s1 = vsha256h2q_u32(s1, prev_s0, tmp);
    };
    auto sched4 = [](uint32x4_t& m0, uint32x4_t m1, uint32x4_t m2, uint32x4_t m3) noexcept {
        m0 = vsha256su0q_u32(m0, m1);
        m0 = vsha256su1q_u32(m0, m2, m3);
    };

    round4(msg0, 0U);
    sched4(msg0, msg1, msg2, msg3);
    round4(msg1, 4U);
    sched4(msg1, msg2, msg3, msg0);
    round4(msg2, 8U);
    sched4(msg2, msg3, msg0, msg1);
    round4(msg3, 12U);
    sched4(msg3, msg0, msg1, msg2);

    round4(msg0, 16U);
    sched4(msg0, msg1, msg2, msg3);
    round4(msg1, 20U);
    sched4(msg1, msg2, msg3, msg0);
    round4(msg2, 24U);
    sched4(msg2, msg3, msg0, msg1);
    round4(msg3, 28U);
    sched4(msg3, msg0, msg1, msg2);

    round4(msg0, 32U);
    sched4(msg0, msg1, msg2, msg3);
    round4(msg1, 36U);
    sched4(msg1, msg2, msg3, msg0);
    round4(msg2, 40U);
    sched4(msg2, msg3, msg0, msg1);
    round4(msg3, 44U);
    sched4(msg3, msg0, msg1, msg2);

    round4(msg0, 48U);
    round4(msg1, 52U);
    round4(msg2, 56U);
    round4(msg3, 60U);

    vst1q_u32(state.data(), vaddq_u32(s0, init_s0));
    vst1q_u32(state.data() + 4U, vaddq_u32(s1, init_s1));
#else
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0U; i < 16U; ++i) {
        w[i] = (static_cast<std::uint32_t>(block[i * 4U]) << 24U) |
               (static_cast<std::uint32_t>(block[i * 4U + 1U]) << 16U) |
               (static_cast<std::uint32_t>(block[i * 4U + 2U]) << 8U) |
               static_cast<std::uint32_t>(block[i * 4U + 3U]);
    }
    for (std::size_t i = 16U; i < 64U; ++i) {
        const std::uint32_t s0 = rotr32(w[i - 15U], 7U) ^ rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
        const std::uint32_t s1 = rotr32(w[i - 2U], 17U) ^ rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    std::uint32_t a = state[0];
    std::uint32_t b = state[1];
    std::uint32_t c = state[2];
    std::uint32_t d = state[3];
    std::uint32_t e = state[4];
    std::uint32_t f = state[5];
    std::uint32_t g = state[6];
    std::uint32_t h = state[7];

    for (std::size_t i = 0U; i < 64U; ++i) {
        const std::uint32_t s1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
        const std::uint32_t ch = (e & f) ^ ((~e) & g);
        const std::uint32_t temp1 = h + s1 + ch + kSha256K[i] + w[i];
        const std::uint32_t s0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
#endif
}

}

Sha256Hasher::Sha256Hasher() noexcept
    : state_{
          0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
          0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
      } {}

void Sha256Hasher::update(std::span<const std::byte> data) noexcept {
    if (data.empty()) {
        return;
    }
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(data.data());
    std::size_t remaining = data.size();
    total_bytes_ += static_cast<std::uint64_t>(remaining);

    if (buf_len_ > 0U && remaining > 0U) {
        const std::size_t take = std::min(64U - buf_len_, remaining);
        std::memcpy(buf_.data() + buf_len_, ptr, take);
        buf_len_ += take;
        ptr += take;
        remaining -= take;
        if (buf_len_ == 64U) {
            sha256_transform(state_, buf_.data());
            buf_len_ = 0U;
        }
    }

    while (remaining >= 64U) {
        sha256_transform(state_, ptr);
        ptr += 64U;
        remaining -= 64U;
    }

    if (remaining > 0U) {
        std::memcpy(buf_.data(), ptr, remaining);
        buf_len_ = remaining;
    }
}

void Sha256Hasher::update_str(std::string_view text) noexcept {
    update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

void Sha256Hasher::update_u8(std::uint8_t value) noexcept {
    const std::byte b = static_cast<std::byte>(value);
    update(std::span<const std::byte>(&b, 1U));
}

void Sha256Hasher::update_u32_le(std::uint32_t value) noexcept {
    const std::array<std::byte, 4> bytes{
        static_cast<std::byte>(value & 0xFFU),
        static_cast<std::byte>((value >> 8U) & 0xFFU),
        static_cast<std::byte>((value >> 16U) & 0xFFU),
        static_cast<std::byte>((value >> 24U) & 0xFFU),
    };
    update(bytes);
}

void Sha256Hasher::update_u64_le(std::uint64_t value) noexcept {
    const std::array<std::byte, 8> bytes{
        static_cast<std::byte>(value & 0xFFULL),
        static_cast<std::byte>((value >> 8U) & 0xFFULL),
        static_cast<std::byte>((value >> 16U) & 0xFFULL),
        static_cast<std::byte>((value >> 24U) & 0xFFULL),
        static_cast<std::byte>((value >> 32U) & 0xFFULL),
        static_cast<std::byte>((value >> 40U) & 0xFFULL),
        static_cast<std::byte>((value >> 48U) & 0xFFULL),
        static_cast<std::byte>((value >> 56U) & 0xFFULL),
    };
    update(bytes);
}

Sha256Digest Sha256Hasher::finalize() noexcept {
    std::array<std::uint8_t, 64> tail{};
    if (buf_len_ > 0U) {
        std::memcpy(tail.data(), buf_.data(), buf_len_);
    }
    tail[buf_len_] = 0x80U;
    if (buf_len_ >= 56U) {
        sha256_transform(state_, tail.data());
        tail.fill(0U);
    }

    const std::uint64_t bit_len = total_bytes_ * 8ULL;
    for (std::size_t i = 0U; i < 8U; ++i) {
        tail[56U + i] = static_cast<std::uint8_t>((bit_len >> (56U - 8U * i)) & 0xFFULL);
    }
    sha256_transform(state_, tail.data());

    Sha256Digest digest{};
    for (std::size_t i = 0U; i < 8U; ++i) {
        const std::uint32_t word = state_[i];
        digest[i * 4U + 0U] = static_cast<std::uint8_t>((word >> 24U) & 0xFFU);
        digest[i * 4U + 1U] = static_cast<std::uint8_t>((word >> 16U) & 0xFFU);
        digest[i * 4U + 2U] = static_cast<std::uint8_t>((word >> 8U) & 0xFFU);
        digest[i * 4U + 3U] = static_cast<std::uint8_t>(word & 0xFFU);
    }
    return digest;
}

std::string sha256_digest_to_hex(const Sha256Digest& digest) {
    static constexpr std::array<char, 16> kHexDigits{
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f',
    };
    std::string out(64U, '0');
    for (std::size_t i = 0U; i < 32U; ++i) {
        out[i * 2U] = kHexDigits[(digest[i] >> 4U) & 0xFU];
        out[i * 2U + 1U] = kHexDigits[digest[i] & 0xFU];
    }
    return out;
}

Sha256Digest sha256_bytes(std::span<const std::byte> data) noexcept {
    Sha256Hasher hasher;
    hasher.update(data);
    return hasher.finalize();
}

std::string sha256_hex_chunks(std::span<const std::span<const std::byte>> chunks) {
    Sha256Hasher hasher;
    for (const auto chunk : chunks) {
        hasher.update(chunk);
    }
    return sha256_digest_to_hex(hasher.finalize());
}

std::string sha256_hex(std::span<const std::byte> data) {
    const std::array<std::span<const std::byte>, 1> chunks{data};
    return sha256_hex_chunks(chunks);
}

std::string sha256_hex(std::string_view text) {
    return sha256_hex(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

}
