#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace dblrefraction {
using Texels = std::array<int,4>; // Inclusive left, top, right, bottom.
constexpr unsigned mipCount=5;
using MipRegions=std::array<Texels,mipCount>;

inline MipRegions ReachableMipTexels(unsigned width,unsigned height,const Texels& viewport){
    MipRegions regions{};
    const auto firstWidth=std::max(16u,(width+1)/2);
    const auto firstHeight=std::max(16u,(height+1)/2);
    const auto tap=[](int pixel,unsigned extent,int mipSize){
        return static_cast<int>(std::floor((pixel+.5)*mipSize/extent-.5));
    };
    for(unsigned i=0;i<mipCount;++i){
        const int w=firstWidth>>i,h=firstHeight>>i;
        // Retain both linear taps plus one texel for rounding at the sampling edge.
        regions[i]={std::clamp(tap(viewport[0],width,w)-1,0,w-1),
                    std::clamp(tap(viewport[1],height,h)-1,0,h-1),
                    std::clamp(tap(viewport[2],width,w)+2,0,w-1),
                    std::clamp(tap(viewport[3],height,h)+2,0,h-1)};
    }
    for(unsigned i=mipCount-1;i>0;--i){
        const int w=firstWidth>>(i-1),h=firstHeight>>(i-1);
        auto& input=regions[i-1];
        const auto& output=regions[i];
        // Reduction also folds an odd input row or column into the last output texel.
        input[0]=std::min(input[0],output[0]*2);
        input[1]=std::min(input[1],output[1]*2);
        input[2]=std::max(input[2],output[2]==(w>>1)-1?w-1:output[2]*2+1);
        input[3]=std::max(input[3],output[3]==(h>>1)-1?h-1:output[3]*2+1);
    }
    return regions;
}
}
