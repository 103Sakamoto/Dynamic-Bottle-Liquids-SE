#include "PerformanceUI.h"
#include "FrameCost.h"
#include <windows.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <format>
#include <vector>
#include <algorithm>
#include <chrono>
#include <spdlog/spdlog.h>
namespace dblui {
CPUClockState cpuClock;
ReceiverTimingState receiverTiming;
using Microsoft::WRL::ComPtr;
namespace {
bool full=false,compact=false;
// The swap-chain/overlay context may be an ENB wrapper. Timing belongs to
// the context that actually submits DBL draws, including query ownership.
ComPtr<ID3D11DeviceContext> queryContext;
bool queryInitializationFailed=false;
struct Slot{std::string label;uintptr_t instance=0;ComPtr<ID3D11Query> start,end;bool pending=false;unsigned epoch=0;uint64_t frame=0;GPUStage stage=GPUStage::Draw;};
std::array<Slot,4096> slots;
struct QueryFrame{ComPtr<ID3D11Query> disjoint;std::vector<int> tokens;bool pending=false,closed=false;};
std::array<QueryFrame,32> queryFrames;
int activeQueryFrame=-1;
unsigned nextSlot=0;
void CloseQueryFrame(){if(activeQueryFrame>=0){auto& f=queryFrames[activeQueryFrame];queryContext->End(f.disjoint.Get());f.closed=true;activeQueryFrame=-1;nextSlot=0;}}
FrameCosts costs;
unsigned epoch=0,updates=0,bubbles=0;
std::uint64_t restingHits=0,restingBuilds=0;
nuka::SimulationTimings sums{},peaks{};
int traceSampleCap=48;
void ResetAttribution();
void Reset(){cpuClock.ticks[0]=cpuClock.ticks[1]=cpuClock.ticks[2]=cpuClock.ticks[3]=0;++cpuClock.epoch;cpuClock.enabled=full||compact;CloseQueryFrame();++epoch;costs={};costs.sampleInterval=16;
receiverTiming={};
receiverTiming.sampled=cpuClock.enabled&&costs.Selected();
ResetAttribution();
sums={};peaks={};updates=bubbles=0;restingHits=restingBuilds=0;}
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
void Poll(){for(auto& f:queryFrames){if(!f.pending||!f.closed)continue;
 D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};auto hr=queryContext->GetData(f.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);if(hr==S_FALSE)continue;
 bool outstanding=false;
 for(auto& token:f.tokens){if(token<0)continue;auto& s=slots[token];UINT64 a=0,b=0;
  auto ha=FAILED(hr)?hr:queryContext->GetData(s.start.Get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH);
  auto hb=FAILED(hr)?hr:queryContext->GetData(s.end.Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH);
  if(ha==S_FALSE||hb==S_FALSE){outstanding=true;continue;}
  s.pending=false;token=-1;if(s.epoch!=epoch)continue;
  bool valid=SUCCEEDED(hr)&&SUCCEEDED(ha)&&SUCCEEDED(hb)&&!d.Disjoint&&d.Frequency&&b>=a;
  if(!valid){costs.Resolve(s.frame,unsigned(s.stage),0,false);continue;}
  double ms=1000.*double(b-a)/d.Frequency;
  if(full&&s.instance&&costs.frames.contains(s.frame)){
   auto& bottle=costs.frames.at(s.frame).bottles[s.instance];
   bottle.profile=s.label;bottle.ms+=ms;++bottle.draws;
  }
  costs.Resolve(s.frame,unsigned(s.stage),ms,true);
 }
 if(!outstanding){f.pending=f.closed=false;f.tokens.clear();}
}}

}
struct FrameSummary {std::uint64_t cpuFrames,gpuFrames,droppedFrames;double cpuAverage,gpuAverage;};
static FrameSummary ReadFrameSummary(){double cpu=0,gpu=0;for(double x:costs.cpuSum)cpu+=x;for(double x:costs.gpuSum)gpu+=x;return {costs.cpuFrames,costs.gpuFrames,costs.droppedFrames,costs.cpuFrames?cpu/costs.cpuFrames:0,costs.gpuFrames?gpu/costs.gpuFrames:0};}
void RecordRestingPose(bool hit){if(Extensive())++(hit?restingHits:restingBuilds);}
bool Enabled(){return full||compact;}
int TraceSampleCap(){return traceSampleCap;}
bool Extensive(){return full;}
static void SetMode(bool detailed,bool brief){full=detailed;compact=!detailed&&brief;Reset();spdlog::info("[DBL-performance] mode={}",full?"extensive":compact?"simple":"off");}
void AddSimulation(const nuka::SimulationTimings& values,unsigned count){if(!Extensive())return;++updates;bubbles=count;for(unsigned i=0;i<7;i++){sums[i]+=values[i];peaks[i]=std::max(peaks[i],values[i]);}}
int BeginGPU(ID3D11DeviceContext* ctx,GPUStage stage){
 if(!Enabled()||!costs.Selected())return -1;
 if((!queryContext&&!InitializeQueries(ctx))||ctx!=queryContext.Get()){costs.Skip();return -1;}
 if(activeQueryFrame<0){
  for(unsigned i=0;i<queryFrames.size();++i){auto& f=queryFrames[i];if(!f.pending&&f.disjoint){f.pending=true;f.closed=false;f.tokens.clear();activeQueryFrame=int(i);ctx->Begin(f.disjoint.Get());break;}}
  if(activeQueryFrame<0){costs.Skip();return -1;}
 }
 for(unsigned attempt=0;attempt<slots.size();++attempt){unsigned i=nextSlot;nextSlot=(nextSlot+1)%slots.size();auto& s=slots[i];if(!s.pending){
  if(!s.start||!s.end){
   ComPtr<ID3D11Device> owner;ctx->GetDevice(&owner);
   D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP,0};
   if(!owner||FAILED(owner->CreateQuery(&desc,s.start.ReleaseAndGetAddressOf()))||
      FAILED(owner->CreateQuery(&desc,s.end.ReleaseAndGetAddressOf()))){costs.Skip();return -1;}
  }
  s.instance=0;s.pending=true;s.epoch=epoch;s.stage=stage;s.frame=costs.Begin();queryFrames[activeQueryFrame].tokens.push_back(int(i));ctx->End(s.start.Get());return int(i);
 }}costs.Skip();return -1;
}
void EndGPU(ID3D11DeviceContext*,int token){if(token>=0)queryContext->End(slots[token].end.Get());}
#include "FrameworkPerformance.inc"
}
