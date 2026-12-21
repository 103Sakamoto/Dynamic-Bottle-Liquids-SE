#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

enum class ProjectionLights { Unknown, NoShadow, Shadow };

struct ProjectionLightSphere {
    float x{},y{},z{},radius{};
};

struct LivePointLightEntry {
    const void* light{};
    float x{},y{},z{},radius{};
};

inline constexpr std::size_t kMaxProjectionPassLights=32;

inline const LivePointLightEntry* FindLivePointLight(
    std::span<const LivePointLightEntry> liveLights,const void* candidate){
    if(!candidate)return nullptr;
    for(const auto& entry:liveLights){
        if(entry.light==candidate)return &entry;
    }
    return nullptr;
}

inline const LivePointLightEntry* FindSingleLivePointLight(
    std::span<const LivePointLightEntry> liveLights,
    const void* const* sceneLights,std::size_t numLights){
    if(!sceneLights||!numLights||liveLights.empty())return nullptr;
    const std::size_t count=std::min(numLights,kMaxProjectionPassLights);
    const LivePointLightEntry* found=nullptr;
    for(std::size_t i=0;i<count;++i){
        const auto* live=FindLivePointLight(liveLights,sceneLights[i]);
        if(!live)continue;
        if(found&&found->light!=live->light)return nullptr;
        found=live;
    }
    return found;
}

inline bool ValidProjectionLightSphere(const ProjectionLightSphere& sphere){
    return std::isfinite(sphere.x)&&std::isfinite(sphere.y)&&std::isfinite(sphere.z)&&
           std::isfinite(sphere.radius)&&sphere.radius>0.f;
}

inline bool ShadowLightMayReach(const ProjectionLightSphere& light,const ProjectionLightSphere& bottle){
    if(!ValidProjectionLightSphere(light)||!ValidProjectionLightSphere(bottle))return true;
    const double x=double(light.x)-bottle.x,y=double(light.y)-bottle.y,z=double(light.z)-bottle.z;
    const double range=double(light.radius)+bottle.radius;
    return x*x+y*y+z*z<=range*range;
}

inline bool PreferPreviousProjectionReceiver(std::size_t previousCoverage,std::size_t competingCoverage){
    return previousCoverage>0&&previousCoverage>=competingCoverage;
}
