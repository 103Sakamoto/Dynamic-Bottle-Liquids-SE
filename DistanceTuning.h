#pragma once
#include <array>
#include <algorithm>
struct DistanceTuning {
 static constexpr std::array<const char*,21> names={"glass_refraction","liquid_refraction","suspended_bubbles","surface_bubbles","wet_film","slosh","waves","reflection_ripples","surface_normals","surface_highlights_reflections","meniscus","glass_highlights_reflections","texture_detail","scene_lighting","liquid_absorption","liquid_transmission","liquid_thickness_shading","base_glass_shading","fresnel_opacity","liquid_cavity_tracing","liquid_simulation"};
 struct Range {bool enabled=false;float start=192,end=256;};
 std::array<Range,21> ranges{{
    {true,192.f,256.f},   // glass_refraction
    {true,192.f,256.f},   // liquid_refraction
    {true,192.f,256.f},   // suspended_bubbles
    {true,192.f,256.f},   // surface_bubbles
    {true,192.f,256.f},   // wet_film
    {true,512.f,768.f},   // slosh
    {true,256.f,384.f},   // waves
    {true,256.f,384.f},   // reflection_ripples
    {true,0.f,384.f},     // surface_normals
    {true,256.f,384.f},   // surface_highlights_reflections
    {true,192.f,256.f},   // meniscus
    {false,512.f,768.f},  // glass_highlights_reflections
    {false,1024.f,2048.f}, // texture_detail
    {false,1024.f,2048.f}, // scene_lighting
    {true,1024.f,2048.f},  // liquid_absorption
    {false,1024.f,2048.f}, // liquid_transmission
    {true,512.f,768.f},   // liquid_thickness_shading
    {false,1024.f,2048.f}, // base_glass_shading
    {true,1024.f,2048.f},  // fresnel_opacity
    {true,1024.f,2048.f},  // liquid_cavity_tracing
    {true,512.f,768.f}    // liquid_simulation
 }};
 // Outer glass does not require a moving liquid simulation or dense trace.
 static float LiquidActivity(const std::array<float,20>& weights){float result=0;for(int k=1;k<7;++k)result=std::max(result,weights[k]);return result;}
 float Weight(int i,float distance)const{auto r=ranges[i];if(!r.enabled)return 1;if(r.end<=r.start)return distance>=r.end?0.f:1.f;float t=std::clamp((distance-r.start)/(r.end-r.start),0.f,1.f);return 1-t*t*(3-2*t);}
};
