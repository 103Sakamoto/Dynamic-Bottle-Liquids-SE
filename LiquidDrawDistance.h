#pragma once
#include <cmath>
// Keep ordinary fallback/preview behavior; native world draws use the same
// configured weights and particle reduction as the deferred world renderer.
template<class GPUData,class Weights>
void ApplyLiquidDrawDistance(GPUData& gpu,const Weights& weights,bool lateDraw,bool nativeWorld){
    if(!lateDraw&&!nativeWorld){
        gpu.eye.x=gpu.eye.y=1;
        gpu.tunedInfo.w=0;
        for(auto& w:gpu.effectWeights)w={1,1,1,1};
        return;
    }
    gpu.wetInfo.x*=weights[4];
    gpu.bubbleInfo.x=std::ceil(gpu.bubbleInfo.x*weights[2]);
    gpu.bubbleInfo.y=std::ceil(gpu.bubbleInfo.y*weights[3]);
    const float shakeScale=std::sqrt(weights[2]);
    const float foamScale=std::sqrt(weights[3]);
    for(int k=0;k<int(gpu.bubbleInfo.x);++k)gpu.bubbles[k].w*=shakeScale;
    for(int k=0;k<int(gpu.bubbleInfo.y);++k)gpu.surfaceBubbles[k].w*=foamScale;
}
