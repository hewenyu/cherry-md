#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace sentinel {

using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256Hasher {
public:
    Sha256Hasher() noexcept;

    void update(std::span<const std::byte> data) noexcept;
    void update_str(std::string_view text) noexcept;
    void update_u8(std::uint8_t value) noexcept;
    void update_u32_le(std::uint32_t value) noexcept;
    void update_u64_le(std::uint64_t value) noexcept;
    [[nodiscard]] Sha256Digest finalize() noexcept;

private:
    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buf_{};
    std::size_t buf_len_{0U};
    std::uint64_t total_bytes_{0ULL};
};

[[nodiscard]] std::string sha256_digest_to_hex(const Sha256Digest& digest);
[[nodiscard]] Sha256Digest sha256_bytes(std::span<const std::byte> data) noexcept;
[[nodiscard]] std::string sha256_hex(std::span<const std::byte> data);
[[nodiscard]] std::string sha256_hex(std::string_view text);
[[nodiscard]] std::string sha256_hex_chunks(std::span<const std::span<const std::byte>> chunks);

}
