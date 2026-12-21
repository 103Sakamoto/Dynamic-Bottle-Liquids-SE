#pragma once
#include <d3d11.h>
#include <dxgi.h>
#include "core/SimulationTimings.h"
#include <atomic>
#include <chrono>
namespace dblui {
enum class GPUStage {
    Prepare,Draw,Compose,CausticDepthCopy,CausticReceiver,CausticTile,
    MaskTextureCopy,ShellTransmission,TmdReflectionReplay,Count
};
inline constexpr unsigned gpuStages=static_cast<unsigned>(GPUStage::Count);
enum class CPUStage {Hooks,Bottles,Compose,Housekeeping};
// Render-thread clock accumulation: every scope is measured, conversion occurs
// once per frame. The monitor already owns all counters on this same thread.
struct CPUClockState {std::atomic<bool> enabled{false};std::atomic<unsigned> epoch{0};long long ticks[4]{};};
extern CPUClockState cpuClock;
struct CPUCost {
 CPUStage stage;bool enabled;unsigned epoch;LARGE_INTEGER start{};
 explicit CPUCost(CPUStage s):stage(s),enabled(cpuClock.enabled.load(std::memory_order_relaxed)),epoch(cpuClock.epoch.load(std::memory_order_relaxed)){if(enabled)QueryPerformanceCounter(&start);}
 ~CPUCost(){if(enabled){LARGE_INTEGER end;QueryPerformanceCounter(&end);if(cpuClock.enabled.load(std::memory_order_relaxed)&&epoch==cpuClock.epoch.load(std::memory_order_relaxed))cpuClock.ticks[unsigned(stage)]+=end.QuadPart-start.QuadPart;}}
};
bool Enabled();
bool Extensive();
void RecordRestingPose(bool hit);
void AddSimulation(const nuka::SimulationTimings&,unsigned bubbles);
int BeginGPU(ID3D11DeviceContext*,GPUStage stage=GPUStage::Draw);
void EndGPU(ID3D11DeviceContext*,int);
struct GPUCost {ID3D11DeviceContext* context;int token;GPUCost(ID3D11DeviceContext* c,GPUStage s,bool measure=true):context(c),token(measure?BeginGPU(c,s):-1){}~GPUCost(){EndGPU(context,token);}};
enum class TileEvent { Hit, OpticalBuild, FocusBuild, Fallback, Count };
enum class ReceiverStage {MaskValidation,LightMatching};
struct ReceiverTimingState {
 std::atomic<bool> sampled{false};
 unsigned long long frames{},calls[2]{};
 long long ticks[2]{};
};
extern ReceiverTimingState receiverTiming;
struct ReceiverTimer {
 ReceiverStage stage;
 bool sampled;
 unsigned epoch;
 LARGE_INTEGER start{};
 explicit ReceiverTimer(ReceiverStage stage):stage(stage),sampled(receiverTiming.sampled.load(std::memory_order_relaxed)),epoch(cpuClock.epoch.load(std::memory_order_relaxed)){
     if(sampled)QueryPerformanceCounter(&start);
 }
 ~ReceiverTimer(){
     if(!sampled||epoch!=cpuClock.epoch.load(std::memory_order_relaxed))return;
     LARGE_INTEGER end{};
     QueryPerformanceCounter(&end);
     receiverTiming.ticks[unsigned(stage)]+=end.QuadPart-start.QuadPart;
     ++receiverTiming.calls[unsigned(stage)];
 }
};
void RecordTile(bool caustic,TileEvent event);
void RegisterFramework();
void LoadUserSettings();
void LabelDraw(int token,const char* name,uintptr_t instance);
int TraceSampleCap();
unsigned MaxActiveBottles();
const char* RequestedCompatibilityMode();
void Present(unsigned instances);
}
