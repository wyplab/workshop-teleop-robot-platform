#include "H264Paraser.h"
#include <cstring>

H264Paraser::H264Paraser()
{

}

H264Paraser::Nal H264Paraser::findNal(const uint8_t *data, uint32_t size)
{
    // Annex B, inclusive end for the existing push API. Accept mixed start codes.
    if(!data || size<4) return {nullptr,nullptr};
    uint32_t begin=0;
    for(uint32_t i=2; i<size; ++i) {
        if(data[i]!=1 || data[i-1] || data[i-2]) continue;
        const auto prefix=i>=3 && !data[i-3] ? i-3 : i-2;
        if(begin) {
            if(prefix<=begin) return {nullptr,nullptr};
            return {const_cast<uint8_t*>(data+begin),const_cast<uint8_t*>(data+prefix-1)};
        }
        begin=i+1;
    }
    if(!begin || begin>=size) return {nullptr,nullptr};
    return {const_cast<uint8_t*>(data+begin),const_cast<uint8_t*>(data+size-1)};
}
