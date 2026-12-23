#include "../../ECloudAssistant/Codec/H264Paraser.h"
#include <cstdio>
int main(){
    uint8_t absent[]={7,8,10,12,14,18};
    auto empty=H264Paraser::findNal(absent,sizeof(absent));
    uint8_t mixed[]={0,0,0,1,0x67,0x42,0,0,1,0x68,0x35,0,0,1,0x65,1};
    auto s=H264Paraser::findNal(mixed,sizeof(mixed));
    bool noStart=!empty.first && !empty.second;
    bool sps=s.first==mixed+4 && s.second==mixed+5;
    auto p=H264Paraser::findNal(mixed+6,sizeof(mixed)-6);
    bool pps=p.first==mixed+9 && p.second==mixed+10;
    uint8_t partial[]={0,0,0,1};
    auto bad=H264Paraser::findNal(partial,4);
    bool truncated=!bad.first && !bad.second;
    std::printf("NAL no_prefix=%d mixed_sps=%d first_pps=%d truncated=%d\n",noStart,sps,pps,truncated);
    return noStart && sps && pps && truncated ? 0 : 1;
}
