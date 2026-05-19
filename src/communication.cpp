#include "communication.h"

namespace paperdedup {

namespace {

std::size_t ceilDiv(std::size_t value, std::size_t divisor)
{
    return value == 0 ? 0 : 1 + ((value - 1) / divisor);
}

} // namespace

AuxiliaryRequestEncoding chooseAuxiliaryRequestEncoding(std::size_t primaryBucketCount,
                                                        std::size_t unresolvedBucketCount)
{
    const auto listBytes = unresolvedBucketCount * kIndexWireBytes;
    const auto bitmapBytes = ceilDiv(primaryBucketCount, 8);
    return listBytes <= bitmapBytes
               ? AuxiliaryRequestEncoding::IndexList
               : AuxiliaryRequestEncoding::Bitmap;
}

const char* toString(AuxiliaryRequestEncoding encoding)
{
    switch (encoding) {
    case AuxiliaryRequestEncoding::IndexList:
        return "index-list";
    case AuxiliaryRequestEncoding::Bitmap:
        return "bitmap";
    }
    return "unknown";
}

} // namespace paperdedup
