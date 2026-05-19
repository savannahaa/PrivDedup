#pragma once

#include "bucket.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace paperdedup {

struct PairwiseMaskSetup {
    std::vector<FieldElement> pairMaskSeeds;
    std::size_t bytesSent = 0;
    std::size_t bytesReceived = 0;

    std::size_t bytesTotal() const { return bytesSent + bytesReceived; }
};

PairwiseMaskSetup establishDirectPairMaskSeeds(std::size_t providerIdx,
                                               std::size_t providerCount,
                                               const std::string& host,
                                               std::uint16_t basePort,
                                               std::uint64_t seed);

} // namespace paperdedup
