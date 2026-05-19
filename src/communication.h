#pragma once

#include <cstddef>
#include <cstdint>

namespace paperdedup {

enum class AuxiliaryRequestEncoding {
    IndexList = 1,
    Bitmap = 2,
};

constexpr std::size_t kIndexWireBytes = sizeof(std::uint64_t);

AuxiliaryRequestEncoding chooseAuxiliaryRequestEncoding(std::size_t primaryBucketCount,
                                                        std::size_t unresolvedBucketCount);

const char* toString(AuxiliaryRequestEncoding encoding);

} // namespace paperdedup
