#include "dataset.h"

#include "hash_util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace paperdedup {

namespace {

void validateDemoInput(std::size_t providerCount,
                         std::size_t setSize,
                         std::size_t bitLength,
                         std::size_t sharedCount)
{
    if (providerCount == 0) {
        throw std::invalid_argument("providerCount must be positive");
    }
    if (setSize == 0) {
        throw std::invalid_argument("setSize must be positive");
    }
    if (bitLength != 64) {
        throw std::invalid_argument("bitLength must be 64");
    }
    if (sharedCount > setSize) {
        throw std::invalid_argument("sharedCount cannot exceed setSize");
    }
}

std::uint64_t maskForBits(std::size_t bits)
{
    return bits == 64 ? std::numeric_limits<std::uint64_t>::max() : ((1ULL << bits) - 1);
}

std::size_t requiredUniqueItemCount(std::size_t providerCount,
                                    std::size_t setSize,
                                    std::size_t sharedCount)
{
    const auto privateCount = setSize - sharedCount;
    const auto maxSize = std::numeric_limits<std::size_t>::max();
    if (privateCount != 0 && providerCount > (maxSize - sharedCount) / privateCount) {
        throw std::invalid_argument("generated demo item count overflows size_t");
    }
    return sharedCount + providerCount * privateCount;
}

void validateUniqueItemSpace(std::size_t providerCount,
                             std::size_t setSize,
                             std::size_t sharedCount)
{
    const auto uniqueItems = requiredUniqueItemCount(providerCount, setSize, sharedCount);
    if (static_cast<Field::u128>(uniqueItems) > Field::modulus()) {
        throw std::invalid_argument("field modulus is too small for collision-free generated input");
    }
}

std::uint64_t feistelPermute(FieldElement seed, std::uint64_t value, std::size_t bitLength)
{
    const auto halfBits = bitLength / 2;
    const auto halfMask = maskForBits(halfBits);
    auto left = (value >> halfBits) & halfMask;
    auto right = value & halfMask;

    for (std::uint64_t round = 0; round < 6; ++round) {
        const auto roundValue = blake3PrfU64s(seed, 0x646174612d707270ULL, round, right) & halfMask;
        const auto nextLeft = right;
        const auto nextRight = (left ^ roundValue) & halfMask;
        left = nextLeft;
        right = nextRight;
    }

    return ((left << halfBits) | right) & maskForBits(bitLength);
}

void appendProviderItems(std::vector<Item>& providerSet,
                         std::size_t providerIdx,
                         std::size_t setSize,
                         std::size_t bitLength,
                         std::size_t sharedCount,
                         FieldElement seed)
{
    providerSet.reserve(setSize);
    const auto privateCount = setSize - sharedCount;
    const auto privateBegin = sharedCount + providerIdx * privateCount;
    const auto privateEnd = privateBegin + privateCount;
    const auto targetEnd = std::max(sharedCount, privateEnd);

    std::uint64_t ordinal = 0;
    std::size_t acceptedIndex = 0;
    while (acceptedIndex < targetEnd) {
        const auto candidate = feistelPermute(seed, ordinal, bitLength);
        if (candidate < Field::modulus()) {
            if (acceptedIndex < sharedCount ||
                (acceptedIndex >= privateBegin && acceptedIndex < privateEnd)) {
                providerSet.emplace_back(candidate);
            }
            ++acceptedIndex;
        }

        if (ordinal == std::numeric_limits<std::uint64_t>::max()) {
            throw std::invalid_argument("generated demo item space exhausted");
        }
        ++ordinal;
    }
}

} // namespace

std::vector<Item> makeDemoProviderSet(std::size_t providerCount,
                                        std::size_t setSize,
                                        std::size_t bitLength,
                                        std::size_t sharedCount,
                                        FieldElement seed,
                                        std::size_t providerIdx)
{
    validateDemoInput(providerCount, setSize, bitLength, sharedCount);
    if (providerIdx >= providerCount) {
        throw std::invalid_argument("providerIdx must be in [0, providerCount)");
    }
    Field::configureElementBits(bitLength);
    validateUniqueItemSpace(providerCount, setSize, sharedCount);

    std::vector<Item> providerSet;
    appendProviderItems(providerSet, providerIdx, setSize, bitLength, sharedCount, seed);
    return providerSet;
}

std::size_t sharedCountForOverlap(std::size_t setSize, double overlapRatio)
{
    if (overlapRatio < 0.0 || overlapRatio > 1.0) {
        throw std::invalid_argument("overlap ratio must be in [0, 1]");
    }
    return static_cast<std::size_t>(std::llround(overlapRatio * static_cast<double>(setSize)));
}


} // namespace paperdedup
