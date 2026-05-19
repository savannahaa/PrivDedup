#pragma once

#include "field.h"

extern "C" {
#include "blake3.h"
}

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace paperdedup {

using Blake3Key = std::array<std::uint8_t, BLAKE3_KEY_LEN>;

constexpr std::uint64_t kFieldU64Purpose = 0x6669656c642d7536ULL;
constexpr std::uint64_t kFieldStringPurpose = 0x6669656c642d7374ULL;
constexpr std::uint64_t kIbltU64Purpose = 0x69626c742d753634ULL;
constexpr std::uint64_t kMixPurpose = 0x6d69782d73656564ULL;


inline std::uint64_t load64LE(const unsigned char* data)
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(data[i]) << (8 * i);
    }
    return value;
}

inline void store64LE(std::uint64_t value, unsigned char* data)
{
    for (std::size_t i = 0; i < 8; ++i) {
        data[i] = static_cast<unsigned char>((value >> (8 * i)) & 0xffU);
    }
}

inline void blake3UpdateU64(blake3_hasher& hash, std::uint64_t value)
{
    unsigned char data[8];
    store64LE(value, data);
    blake3_hasher_update(&hash, data, sizeof(data));
}

inline void deriveBlake3Key(std::uint64_t seed,
                            std::uint64_t purpose,
                            std::uint8_t key[BLAKE3_KEY_LEN])
{
    blake3_hasher hash;
    blake3_hasher_init_derive_key(&hash, "PrivDedup BLAKE3 PRF key derivation v1");
    blake3UpdateU64(hash, seed);
    blake3UpdateU64(hash, purpose);
    blake3_hasher_finalize(&hash, key, BLAKE3_KEY_LEN);
}

inline Blake3Key makeBlake3Key(std::uint64_t seed, std::uint64_t purpose)
{
    Blake3Key key{};
    deriveBlake3Key(seed, purpose, key.data());
    return key;
}

inline std::uint64_t finalizeBlake3U64(blake3_hasher& hash)
{
    unsigned char out[8];
    blake3_hasher_finalize(&hash, out, sizeof(out));
    return load64LE(out);
}

inline std::uint64_t blake3PrfU64s(const Blake3Key& key,
                                std::uint64_t a,
                                std::uint64_t b = 0,
                                std::uint64_t c = 0)
{
    blake3_hasher hash;
    blake3_hasher_init_keyed(&hash, key.data());
    blake3UpdateU64(hash, a);
    blake3UpdateU64(hash, b);
    blake3UpdateU64(hash, c);
    return finalizeBlake3U64(hash);
}

inline std::uint64_t blake3PrfU64s(std::uint64_t seed,
                                std::uint64_t purpose,
                                std::uint64_t a,
                                std::uint64_t b = 0,
                                std::uint64_t c = 0)
{
    return blake3PrfU64s(makeBlake3Key(seed, purpose), a, b, c);
}

inline std::uint64_t blake3PrfBytes(const Blake3Key& key,
                                    std::string_view value,
                                    std::uint64_t domain = 0)
{
    blake3_hasher hash;
    blake3_hasher_init_keyed(&hash, key.data());
    blake3UpdateU64(hash, domain);
    blake3_hasher_update(&hash, value.data(), value.size());
    return finalizeBlake3U64(hash);
}

inline std::uint64_t blake3PrfBytes(std::uint64_t seed,
                                    std::uint64_t purpose,
                                    std::string_view value,
                                    std::uint64_t domain = 0)
{
    return blake3PrfBytes(makeBlake3Key(seed, purpose), value, domain);
}

inline std::uint64_t mix(std::uint64_t seed, std::uint64_t value)
{
    return blake3PrfU64s(seed, kMixPurpose, value);
}

inline std::uint64_t hashToField(std::uint64_t seed, std::uint64_t a, std::uint64_t b = 0, std::uint64_t c = 0)
{
    return blake3PrfU64s(seed, kFieldU64Purpose, a, b, c) % Field::modulus();
}

inline std::uint64_t hashToField(std::uint64_t seed, std::string_view value, std::uint64_t domain = 0)
{
    return blake3PrfBytes(seed, kFieldStringPurpose, value, domain) % Field::modulus();
}

inline std::uint64_t hashToField(const Blake3Key& key, std::uint64_t a, std::uint64_t b = 0, std::uint64_t c = 0)
{
    return blake3PrfU64s(key, a, b, c) % Field::modulus();
}

inline std::uint64_t nonZeroHashToField(std::uint64_t seed, std::uint64_t a, std::uint64_t b = 0, std::uint64_t c = 0)
{
    auto value = hashToField(seed, a, b, c);
    return value == 0 ? 1 : value;
}

inline std::size_t hashIndex(std::uint64_t seed, std::uint64_t item, std::uint32_t hashId, std::size_t bucketCount)
{
    std::uint8_t key[BLAKE3_KEY_LEN];
    deriveBlake3Key(seed, kIbltU64Purpose, key);
    blake3_hasher hash;
    blake3_hasher_init_keyed(&hash, key);
    blake3UpdateU64(hash, hashId);
    blake3UpdateU64(hash, static_cast<std::uint64_t>(bucketCount));
    blake3UpdateU64(hash, item);
    return static_cast<std::size_t>(finalizeBlake3U64(hash) % bucketCount);
}

inline std::size_t hashIndex(const Blake3Key& key, std::uint64_t item, std::uint32_t hashId, std::size_t bucketCount)
{
    blake3_hasher hash;
    blake3_hasher_init_keyed(&hash, key.data());
    blake3UpdateU64(hash, hashId);
    blake3UpdateU64(hash, static_cast<std::uint64_t>(bucketCount));
    blake3UpdateU64(hash, item);
    return static_cast<std::size_t>(finalizeBlake3U64(hash) % bucketCount);
}

inline std::uint64_t stringSeed(const std::string& text, std::uint64_t seed)
{
    return blake3PrfBytes(seed, 0x7374722d73656564ULL, text);
}

} // namespace paperdedup
