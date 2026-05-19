#pragma once

#include "bucket.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace paperdedup {

using Item = std::uint64_t;
std::vector<Item> makeDemoProviderSet(std::size_t providerCount,
                                        std::size_t setSize,
                                        std::size_t bitLength,
                                        std::size_t sharedCount,
                                        FieldElement seed,
                                        std::size_t providerIdx);

std::size_t sharedCountForOverlap(std::size_t setSize, double overlapRatio);


} // namespace paperdedup
