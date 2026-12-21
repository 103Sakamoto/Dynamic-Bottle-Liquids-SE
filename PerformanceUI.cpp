#include "PerformanceUI.h"
#include "FrameCost.h"
#include <windows.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>
#include <vector>
#include <algorithm>
#include <chrono>
#include <spdlog/spdlog.h>
namespace dblui {
CPUClockState cpuClock;
ReceiverTimingState receiverTiming;
using Microsoft::WRL::ComPtr;
namespace {
std::atomic<bool> full{false},compact{false};
// The swap-chain/overlay context may be an ENB wrapper. Timing belongs to
// the context that actually submits DBL draws, including query ownership.
ComPtr<ID3D11DeviceContext> queryContext;
bool queryInitializationFailed=false;
struct Slot{std::string label;uintptr_t instance=0;ComPtr<ID3D11Query> start,end;bool pending=false;unsigned epoch=0;uint64_t frame=0;GPUStage stage=GPUStage::Draw;};
std::array<Slot,4096> slots;
struct QueryFrame{ComPtr<ID3D11Query> disjoint;std::vector<int> tokens;uint64_t submittedTick=0;bool pending=false,closed=false;};
std::array<QueryFrame,32> queryFrames;
int activeQueryFrame=-1;
unsigned nextSlot=0;
uint64_t pollTick=0;
static constexpr uint64_t maxStalledQueryTicks=128;
void CloseQueryFrame(){if(activeQueryFrame>=0){auto& f=queryFrames[activeQueryFrame];queryContext->End(f.disjoint.Get());f.closed=true;activeQueryFrame=-1;}}
FrameCosts costs;
unsigned epoch=0,updates=0,bubbles=0;
std::uint64_t restingHits=0,restingBuilds=0;
nuka::SimulationTimings sums{},peaks{};
std::atomic<int> traceSampleCap{48};
std::atomic<unsigned> maxActiveBottles{0};
std::string requestedCompatibilityMode{"auto"};
void ResetAttribution();
void Reset(){
 cpuClock.ticks[0]=cpuClock.ticks[1]=cpuClock.ticks[2]=cpuClock.ticks[3]=0;
 cpuClock.epoch.fetch_add(1,std::memory_order_acq_rel);
 const bool activeMode=full.load(std::memory_order_relaxed)||compact.load(std::memory_order_relaxed);
 cpuClock.enabled.store(activeMode,std::memory_order_release);
 CloseQueryFrame();++epoch;
 for(auto& f:queryFrames){
  if(f.pending){
   for(int token:f.tokens)if(token>=0){slots[token].pending=false;slots[token].start.Reset();slots[token].end.Reset();}
   f.pending=f.closed=false;f.tokens.clear();f.disjoint.Reset();
  }
 }
 costs={};costs.sampleInterval=16;
 receiverTiming.frames=0;
 receiverTiming.calls[0]=receiverTiming.calls[1]=0;
 receiverTiming.ticks[0]=receiverTiming.ticks[1]=0;
 receiverTiming.sampled.store(activeMode&&costs.Selected(),std::memory_order_relaxed);
 ResetAttribution();
 sums={};peaks={};updates=bubbles=0;restingHits=restingBuilds=0;
}
bool InitializeQueries(ID3D11DeviceContext* ctx){
 if(queryInitializationFailed||!ctx||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
 ComPtr<ID3D11Device> owner;ctx->GetDevice(&owner);if(!owner)return false;
 auto create=[&](D3D11_QUERY kind,ComPtr<ID3D11Query>& query){D3D11_QUERY_DESC desc{kind,0};return SUCCEEDED(owner->CreateQuery(&desc,&query));};
 bool ok=true;
 for(auto& f:queryFrames){ok=create(D3D11_QUERY_TIMESTAMP_DISJOINT,f.disjoint)&&ok;f.tokens.reserve(256);}

 if(!ok){queryInitializationFailed=true;spdlog::error("[DBL-GPU-context] Query creation failed on draw device; GPU timing unavailable");return false;}
 queryContext=ctx;
 spdlog::info("[DBL-GPU-context] Timing queries use the bottle draw context");
 return true;
}
void Poll(){
 ++pollTick;
 for(auto& f:queryFrames){
  if(!f.pending||!f.closed)continue;
  const bool expired=pollTick>f.submittedTick&&(pollTick-f.submittedTick)>maxStalledQueryTicks;
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
  auto hr=f.disjoint?queryContext->GetData(f.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH):E_FAIL;
  if(hr==S_FALSE&&!expired)continue;
  if(hr==S_FALSE&&expired){
   for(auto& token:f.tokens){
    if(token<0)continue;
    auto& s=slots[token];
    s.pending=false;s.start.Reset();s.end.Reset();token=-1;
    if(s.epoch==epoch)costs.Resolve(s.frame,unsigned(s.stage),0,false);
   }
   f.pending=f.closed=false;f.tokens.clear();f.disjoint.Reset();
   continue;
  }
  bool outstanding=false;
  for(auto& token:f.tokens){if(token<0)continue;auto& s=slots[token];UINT64 a=0,b=0;
   auto ha=FAILED(hr)||!s.start?E_FAIL:queryContext->GetData(s.start.Get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH);
   auto hb=FAILED(hr)||!s.end?E_FAIL:queryContext->GetData(s.end.Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH);
   if((ha==S_FALSE||hb==S_FALSE)&&!expired){outstanding=true;continue;}
   if(ha==S_FALSE||hb==S_FALSE){s.start.Reset();s.end.Reset();}
   s.pending=false;token=-1;if(s.epoch!=epoch)continue;
   bool valid=SUCCEEDED(hr)&&SUCCEEDED(ha)&&SUCCEEDED(hb)&&!d.Disjoint&&d.Frequency&&b>=a;
   if(!valid){costs.Resolve(s.frame,unsigned(s.stage),0,false);continue;}
   double ms=1000.*double(b-a)/d.Frequency;
   if(full.load(std::memory_order_relaxed)&&s.instance&&costs.frames.contains(s.frame)){
    auto& bottle=costs.frames.at(s.frame).bottles[s.instance];
    bottle.profile=s.label;bottle.ms+=ms;++bottle.draws;
   }
   costs.Resolve(s.frame,unsigned(s.stage),ms,true);
  }
  if(!outstanding){f.pending=f.closed=false;f.tokens.clear();}
 }
}

}
struct FrameSummary {std::uint64_t cpuFrames,gpuFrames,droppedFrames;double cpuAverage,gpuAverage;};
static FrameSummary ReadFrameSummary(){double cpu=0,gpu=0;for(double x:costs.cpuSum)cpu+=x;for(double x:costs.gpuSum)gpu+=x;return {costs.cpuFrames,costs.gpuFrames,costs.droppedFrames,costs.cpuFrames?cpu/costs.cpuFrames:0,costs.gpuFrames?gpu/costs.gpuFrames:0};}
void RecordRestingPose(bool hit){if(Extensive())++(hit?restingHits:restingBuilds);}
bool Enabled(){return full.load(std::memory_order_relaxed)||compact.load(std::memory_order_relaxed);}
int TraceSampleCap(){return traceSampleCap.load(std::memory_order_relaxed);}
unsigned MaxActiveBottles(){return maxActiveBottles.load(std::memory_order_relaxed);}
const char* RequestedCompatibilityMode(){return requestedCompatibilityMode.c_str();}
bool Extensive(){return full.load(std::memory_order_relaxed);}
static void SetMode(bool detailed,bool brief){
 full.store(detailed,std::memory_order_relaxed);
 compact.store(!detailed&&brief,std::memory_order_relaxed);
 Reset();
 spdlog::info("[DBL-performance] mode={}",detailed?"extensive":(!detailed&&brief)?"simple":"off");
}
void AddSimulation(const nuka::SimulationTimings& values,unsigned count){if(!Extensive())return;++updates;bubbles=count;for(unsigned i=0;i<7;i++){sums[i]+=values[i];peaks[i]=std::max(peaks[i],values[i]);}}
int BeginGPU(ID3D11DeviceContext* ctx,GPUStage stage){
 if(!Enabled()||!costs.Selected())return -1;
 if((!queryContext&&!InitializeQueries(ctx))||ctx!=queryContext.Get()){costs.Skip();return -1;}
 if(activeQueryFrame<0){
  for(unsigned i=0;i<queryFrames.size();++i){
   auto& f=queryFrames[i];
   if(!f.pending){
    if(!f.disjoint){
     ComPtr<ID3D11Device> owner;ctx->GetDevice(&owner);
     D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
     if(!owner||FAILED(owner->CreateQuery(&desc,&f.disjoint)))continue;
    }
    f.pending=true;f.closed=false;f.submittedTick=pollTick;f.tokens.clear();activeQueryFrame=int(i);ctx->Begin(f.disjoint.Get());break;
   }
  }
  if(activeQueryFrame<0){costs.Skip();return -1;}
 }
 for(unsigned attempt=0;attempt<slots.size();++attempt){unsigned i=nextSlot;nextSlot=(nextSlot+1)%slots.size();auto& s=slots[i];if(!s.pending){
  if(!s.start||!s.end){
   ComPtr<ID3D11Device> owner;ctx->GetDevice(&owner);
   D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP,0};
   if(!owner||FAILED(owner->CreateQuery(&desc,s.start.ReleaseAndGetAddressOf()))||
      FAILED(owner->CreateQuery(&desc,s.end.ReleaseAndGetAddressOf()))){costs.Skip();return -1;}
  }
  s.label.clear();s.instance=0;s.pending=true;s.epoch=epoch;s.stage=stage;s.frame=costs.Begin();queryFrames[activeQueryFrame].tokens.push_back(int(i));ctx->End(s.start.Get());return int(i);
 }}costs.Skip();return -1;
}
void EndGPU(ID3D11DeviceContext*,int token){if(token>=0)queryContext->End(slots[token].end.Get());}
#include "FrameworkPerformance.inc"
}
