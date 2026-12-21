/* SKSE Menu Framework 3 optional C exports. All callbacks run on its render
   thread. Only register after verifying the complete interface. */
void LabelDraw(int token,const char* name,uintptr_t instance){
    if(token<0||!full.load(std::memory_order_relaxed)||!name)return;
    slots[token].label=name;slots[token].instance=instance;
}
namespace {
uint64_t tileEvents[2][unsigned(TileEvent::Count)]{};
}
void RecordTile(bool caustic,TileEvent event){
    if(Enabled())++tileEvents[caustic][unsigned(event)];
}
namespace {
uint64_t measuredFrames=0;
struct CausticInterval {
    uint64_t frames{},copies{},draws{};
    double depth{},receiver{},tile{};
} previousCaustic;
std::map<std::string,double> profileTotals;
std::map<uintptr_t,FrameCosts::Frame::Bottle> instanceTotals;
void CompleteFrame(uint64_t,const FrameCosts::Frame& frame){
    if(!full.load(std::memory_order_relaxed))return;
    ++measuredFrames;
    for(const auto& [id,bottle]:frame.bottles){
        profileTotals[bottle.profile]+=bottle.ms;
        auto& total=instanceTotals[id];total.profile=bottle.profile;total.ms+=bottle.ms;total.draws+=bottle.draws;
    }
}
void ResetAttribution(){
    for(auto& events:tileEvents)std::fill(std::begin(events),std::end(events),0);
    previousCaustic={};
    measuredFrames=0;profileTotals.clear();instanceTotals.clear();costs.onComplete=CompleteFrame;
}
void ReportAttribution(){
    if(!full.load(std::memory_order_relaxed)||!measuredFrames)return;
    const double frames=double(measuredFrames);
    std::vector<std::pair<double,std::string>> profiles;
    for(const auto& [name,ms]:profileTotals)profiles.emplace_back(ms/frames,name);
    std::sort(profiles.rbegin(),profiles.rend());
    for(size_t i=0;i<std::min<size_t>(10,profiles.size());++i)
        spdlog::info("[DBL-profile-cost] rank={} profile={} draw_ms_per_frame={:.4f} baseline_frames={}",i+1,profiles[i].second,profiles[i].first,measuredFrames);
    std::vector<std::pair<double,uintptr_t>> instances;
    for(const auto& [id,total]:instanceTotals)instances.emplace_back(total.ms/frames,id);
    std::sort(instances.rbegin(),instances.rend());
    for(size_t i=0;i<std::min<size_t>(10,instances.size());++i){
        const auto& [ms,id]=instances[i];const auto& bottle=instanceTotals.at(id);
        spdlog::info("[DBL-instance-cost] rank={} shape={:x} profile={} draw_ms_per_frame={:.4f} draws={}",i+1,id,bottle.profile,ms,bottle.draws);
    }

}
struct HudPoint { float x,y; };
struct Framework {
    void (*section)(const char*,void (*)()){};
    int64_t (*hud)(void (*)()){};
    int64_t (*events)(void (*)(int),float){};
    void (*text)(const char*,const char*){};
    bool (*checkbox)(const char*,bool*){};
    bool (*button)(const char*,HudPoint){};
    void* (*foreground)(){};
    void (*addText)(void*,HudPoint,unsigned,const char*,const char*){};
} framework;


std::atomic<bool> registered{false},compactRequested{false};
std::atomic<bool> pageDrawn{false},requestedFull{false},requestedCompact{false},pendingModeSync{false},pendingReset{false};
bool keyDown=false;
unsigned trackedBottles=0;
struct DisplaySnapshot {
    FrameSummary summary{};
    bool reliable=false;
    double cpuMax=0,gpuMax=0;
    std::array<double,4> cpuSum{};
    std::array<double,gpuStages> gpuSum{};
    nuka::SimulationTimings sums{},peaks{};
    unsigned trackedBottles=0,updates=0,bubbles=0;
    std::uint64_t restingHits=0,restingBuilds=0;
};
std::mutex displayMutex;
DisplaySnapshot displaySnapshot;
void PublishDisplaySnapshot(){
    DisplaySnapshot next{};
    next.summary=ReadFrameSummary();
    next.reliable=costs.Reliable();
    next.cpuMax=costs.cpuMax;
    next.gpuMax=costs.gpuMax;
    next.cpuSum=costs.cpuSum;
    next.gpuSum=costs.gpuSum;
    next.sums=sums;
    next.peaks=peaks;
    next.trackedBottles=trackedBottles;
    next.updates=updates;
    next.bubbles=bubbles;
    next.restingHits=restingHits;
    next.restingBuilds=restingBuilds;
    std::lock_guard lock(displayMutex);
    displaySnapshot=next;
}
DisplaySnapshot ReadDisplaySnapshot(){
    std::lock_guard lock(displayMutex);
    return displaySnapshot;
}
void RequestVisibility(bool detailed,bool brief){
    requestedFull.store(detailed,std::memory_order_relaxed);
    requestedCompact.store(!detailed&&brief,std::memory_order_relaxed);
    pendingModeSync.store(true,std::memory_order_release);
}
struct Shortcut { int key=VK_F8; bool ctrl=true,shift=false,alt=false; } shortcut;
const std::filesystem::path& SettingsPath(){
    static const std::filesystem::path path=[]{
        std::error_code ec;
        auto resolved=std::filesystem::absolute(L"Data/SKSE/Plugins/DBLPerformance.ini",ec);
        return ec?std::filesystem::path(L"Data/SKSE/Plugins/DBLPerformance.ini"):resolved;
    }();
    return path;
}

bool listening=false;
std::array<bool,256> heldKeys{};
bool Pressed(int key){return (GetAsyncKeyState(key)&0x8000)!=0;}
bool BindableKey(int key){
    return key>=VK_BACK && key<255 && key!=VK_ESCAPE && key!=VK_SHIFT &&
        key!=VK_CONTROL && key!=VK_MENU && key!=VK_LWIN && key!=VK_RWIN &&
        !(key>=VK_LSHIFT && key<=VK_RMENU) && MapVirtualKeyW(key,MAPVK_VK_TO_VSC_EX)!=0;
}
std::string ShortcutLabel(){
    UINT scan=MapVirtualKeyW(shortcut.key,MAPVK_VK_TO_VSC_EX);
    LONG flags=((scan&0xff)<<16) | ((scan&0xff00)?1<<24:0);
    wchar_t name[64]{};
    char utf8[256]{};
    if(GetKeyNameTextW(flags,name,64))WideCharToMultiByte(CP_UTF8,0,name,-1,utf8,sizeof(utf8),nullptr,nullptr);
    return std::format("Compact overlay shortcut: {}{}{}{}",shortcut.ctrl?"Ctrl+":"",
        shortcut.shift?"Shift+":"",shortcut.alt?"Alt+":"",*utf8?std::string(utf8):std::format("Key {}",shortcut.key));
}
bool SaveMaxActiveBottles(unsigned value){
    const auto& path=SettingsPath();
    return WritePrivateProfileStringW(L"Performance",L"MaxActiveBottles",std::to_wstring(value).c_str(),path.c_str())!=0;
}
void LoadShortcut(){
    const auto& path=SettingsPath();
    auto read=[&](const wchar_t* key,int fallback){
        return int(GetPrivateProfileIntW(L"CompactOverlay",key,fallback,path.c_str()));
    };
    int legacy=VK_F1+std::clamp(read(L"FunctionKey",8),1,12)-1;
    int key=read(L"VirtualKey",legacy);
    shortcut.key=BindableKey(key)?key:legacy;
    shortcut.ctrl=read(L"Ctrl",1)!=0;
    shortcut.shift=read(L"Shift",0)!=0;
    shortcut.alt=read(L"Alt",0)!=0;
}
bool SaveShortcut(){
    const auto& path=SettingsPath();
    auto write=[&](const wchar_t* key,int value){
        return WritePrivateProfileStringW(L"CompactOverlay",key,std::to_wstring(value).c_str(),path.c_str())!=0;
    };
    return write(L"VirtualKey",shortcut.key)&&write(L"Ctrl",shortcut.ctrl)&&
        write(L"Shift",shortcut.shift)&&write(L"Alt",shortcut.alt);
}
bool Focused(){
    DWORD process=0;
    HWND window=GetForegroundWindow();
    GetWindowThreadProcessId(window,&process);
    return process==GetCurrentProcessId()&&!IsIconic(window);
}
void RenderHud(){
    bool down=Pressed(shortcut.key);
    bool focused=Focused();
    if(focused&&!listening&&down&&!keyDown&&Pressed(VK_CONTROL)==shortcut.ctrl&&
       Pressed(VK_SHIFT)==shortcut.shift&&Pressed(VK_MENU)==shortcut.alt){
        const bool next=!compactRequested.load(std::memory_order_relaxed);
        compactRequested.store(next,std::memory_order_relaxed);
        if(!pageDrawn.load(std::memory_order_relaxed))RequestVisibility(false,next);
    }
    keyDown=down;
    if(!compactRequested.load(std::memory_order_relaxed)||!focused)return;
    auto draw=framework.foreground();
    if(!draw)return;
    const auto snap=ReadDisplaySnapshot();
    auto gpu=snap.reliable?std::format("{:.3f} ms",snap.summary.gpuAverage):std::string("sampling...");
    auto label=std::format("DBL   CPU {:.3f} ms   GPU {}   Bottles {}",snap.summary.cpuAverage,gpu,snap.trackedBottles);
    framework.addText(draw,{17,17},0xff000000,label.c_str(),nullptr);
    framework.addText(draw,{16,16},0xffffffff,label.c_str(),nullptr);
}
void RenderPage(){
    pageDrawn.store(true,std::memory_order_relaxed);
    if(!Focused()){listening=false;return;}
    int currentCap=traceSampleCap.load(std::memory_order_relaxed);
    auto sampleLabel=std::format("Maximum liquid trace samples: {}",currentCap);
    framework.text(sampleLabel.c_str(),nullptr);
    if(framework.button("Decrease samples by 12",{0,0}))traceSampleCap.store(std::max(12,currentCap-12),std::memory_order_relaxed);
    if(framework.button("Increase samples by 12",{0,0}))traceSampleCap.store(std::min(192,currentCap+12),std::memory_order_relaxed);
    if(framework.button("Restore 48 samples",{0,0}))traceSampleCap.store(48,std::memory_order_relaxed);
    unsigned currentMaxBottles=maxActiveBottles.load(std::memory_order_relaxed);
    auto bottleCapLabel=currentMaxBottles
        ? std::format("Max dynamic world bottles (nearest): {}",currentMaxBottles)
        : std::string("Max dynamic world bottles (nearest): Unlimited");
    framework.text(bottleCapLabel.c_str(),nullptr);
    if(framework.button("Decrease bottle cap by 4",{0,0})){
        const unsigned next=currentMaxBottles<=4?0u:(currentMaxBottles-4u);
        maxActiveBottles.store(next,std::memory_order_relaxed);
        SaveMaxActiveBottles(next);
    }
    if(framework.button("Increase bottle cap by 4",{0,0})){
        const unsigned next=currentMaxBottles==0?8u:std::min(256u,currentMaxBottles+4u);
        maxActiveBottles.store(next,std::memory_order_relaxed);
        SaveMaxActiveBottles(next);
    }
    if(framework.button("Unlimited bottles",{0,0})){
        maxActiveBottles.store(0u,std::memory_order_relaxed);
        SaveMaxActiveBottles(0u);
    }
    bool compactFlag=compactRequested.load(std::memory_order_relaxed);
    if(framework.checkbox("Show compact overlay",&compactFlag))
        compactRequested.store(compactFlag,std::memory_order_relaxed);
    static bool saveFailed=false;
    if(!listening){
        if(framework.button(ShortcutLabel().c_str(),{0,0})){
            for(int key=VK_BACK;key<255;++key)heldKeys[key]=Pressed(key);
            listening=true;
        }
    }else{
        framework.text("Press a shortcut. Esc cancels.",nullptr);
        for(int key=VK_BACK;key<255;++key){
            bool down=Pressed(key);
            bool fresh=down&&!heldKeys[key];
            heldKeys[key]=down;
            if(!fresh)continue;
            if(key==VK_ESCAPE){listening=false;break;}
            if(!BindableKey(key))continue;
            shortcut={key,Pressed(VK_CONTROL),Pressed(VK_SHIFT),Pressed(VK_MENU)};
            keyDown=true;
            listening=false;
            saveFailed=!SaveShortcut();
            break;
        }
    }
    if(saveFailed)framework.text("Could not save the shortcut. It applies for this session.",nullptr);
    if(framework.button("Reset measurements",{0,0}))pendingReset.store(true,std::memory_order_release);
    auto line=[](const std::string& s){framework.text(s.c_str(),nullptr);};
    const auto snap=ReadDisplaySnapshot();
    const auto& frame=snap.summary;
    line(std::format("DBL CPU {:.3f} ms/frame average, {:.3f} ms peak",frame.cpuAverage,snap.cpuMax));
    line(snap.reliable?std::format("GPU {:.3f} ms/sampled frame, {:.3f} ms peak",frame.gpuAverage,snap.gpuMax):
                       std::string("GPU timing is warming up or has insufficient valid samples."));
    line(std::format("{} tracked bottles, {} simulation updates, {} bubbles on last update",snap.trackedBottles,snap.updates,snap.bubbles));
    const char* cpuNames[]{"Hook matching","Bottle CPU","Late composition","Housekeeping"};
    constexpr const char* gpuNames[]{"Preparation and copies","Bottle draws","Late composition and copies","Caustic depth copy","Caustic receiver draw","Caustic tile preparation",
        "Shadow mask texture copy","Shell transmission draw","TMD reflection replay"};
    static_assert(std::size(gpuNames)==gpuStages);
    for(unsigned i=0;i<4;++i)line(std::format("{}: {:.3f} ms/frame",cpuNames[i],frame.cpuFrames?snap.cpuSum[i]/frame.cpuFrames:0));
    if(snap.reliable)for(unsigned i=0;i<gpuStages;++i)line(std::format("GPU {}: {:.3f} ms/frame",gpuNames[i],frame.gpuFrames?snap.gpuSum[i]/frame.gpuFrames:0));
    for(unsigned i=0;i<7;++i)line(std::format("{}: {:.3f} avg / {:.3f} peak ms/update",nuka::SimulationStageNames[i],snap.updates?snap.sums[i]/snap.updates:0,snap.peaks[i]));
    line(std::format("Rest pose cache: {} hits, {} solves",snap.restingHits,snap.restingBuilds));
    line(std::format("GPU sample frames: {} complete, {} dropped",frame.gpuFrames,frame.droppedFrames));
}
void LogTimingSummary(){
    if(!costs.cpuFrames)return;
    ReportAttribution();
    for(unsigned pass=0;pass<2;++pass){
        auto& events=tileEvents[pass];
        spdlog::info("[DBL-tile-cache] pass={} hits={} optical_rebuilds={} focus_rebuilds={} fallbacks={}",
            pass?"caustic":"shadow",events[0],events[1],events[2],events[3]);
        std::fill(std::begin(events),std::end(events),0);
    }
    auto avg=ReadFrameSummary();
    if(receiverTiming.frames){
        static const double millisecondsPerTick=[](){
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            return 1000./frequency.QuadPart;
        }();
        spdlog::info("[DBL-receiver-cost] sampled_cpu_frames={} mask_validation_calls={} mask_validation_ms_per_sampled_frame={:.6f} light_matching_calls={} light_matching_ms_per_sampled_frame={:.6f}",
            receiverTiming.frames,
            receiverTiming.calls[0],receiverTiming.ticks[0]*millisecondsPerTick/receiverTiming.frames,
            receiverTiming.calls[1],receiverTiming.ticks[1]*millisecondsPerTick/receiverTiming.frames);
    }
    const double divisor=double(std::max<uint64_t>(1,costs.gpuFrames));
    constexpr unsigned depth=unsigned(GPUStage::CausticDepthCopy), receiver=unsigned(GPUStage::CausticReceiver),
                       tile=unsigned(GPUStage::CausticTile);
    const CausticInterval current{avg.gpuFrames,costs.gpuCalls[depth],costs.gpuCalls[receiver],
                                  costs.gpuSum[depth],costs.gpuSum[receiver],costs.gpuSum[tile]};
    if(current.frames>previousCaustic.frames){
        const auto frames=current.frames-previousCaustic.frames;
        spdlog::info("[DBL-caustic-cost] sampled_frames={} depth_copies={} receiver_draws={} depth_copy_ms={:.5f} receiver_ms={:.5f} tile_ms={:.5f}",
            frames,current.copies-previousCaustic.copies,current.draws-previousCaustic.draws,
            (current.depth-previousCaustic.depth)/frames,(current.receiver-previousCaustic.receiver)/frames,
            (current.tile-previousCaustic.tile)/frames);
        previousCaustic=current;
    }
    spdlog::info("[DBL-frame-cost] mode={} cpu_ms={:.3f} gpu_ms={:.3f} reliable={} prepare_ms={:.3f} draw_ms={:.3f} compose_ms={:.3f} caustic_depth_copy_ms={:.5f} caustic_receiver_ms={:.5f} caustic_tile_ms={:.5f} caustic_depth_copies={} caustic_receiver_draws={} sampled_frames={} dropped={} tracked={}",
        full.load(std::memory_order_relaxed)?"detailed":"compact",avg.cpuAverage,avg.gpuAverage,costs.Reliable(),
        costs.gpuSum[0]/divisor,costs.gpuSum[1]/divisor,costs.gpuSum[2]/divisor,
        costs.gpuSum[3]/divisor,costs.gpuSum[4]/divisor,costs.gpuSum[5]/divisor,
        costs.gpuCalls[3],costs.gpuCalls[4],avg.gpuFrames,avg.droppedFrames,trackedBottles);
    if(avg.gpuFrames){
        constexpr auto mask=unsigned(GPUStage::MaskTextureCopy);
        constexpr auto shell=unsigned(GPUStage::ShellTransmission);
        constexpr auto replay=unsigned(GPUStage::TmdReflectionReplay);
        spdlog::info("[DBL-optics-cost] sampled_frames={} reliable={} mask_copy_calls={} mask_copy_ms_per_sampled_frame={:.6f} shell_transmission_calls={} shell_transmission_ms_per_sampled_frame={:.6f} tmd_reflection_replay_calls={} tmd_reflection_replay_ms_per_sampled_frame={:.6f}",
            avg.gpuFrames,costs.Reliable(),
            costs.gpuCalls[mask],costs.gpuSum[mask]/divisor,
            costs.gpuCalls[shell],costs.gpuSum[shell]/divisor,
            costs.gpuCalls[replay],costs.gpuSum[replay]/divisor);
    }
    if(auto logger=spdlog::default_logger())logger->flush();
}
void Visibility(bool detailed,bool brief){
    const bool nextCompact=!detailed&&brief;
    if(full.load(std::memory_order_relaxed)==detailed&&compact.load(std::memory_order_relaxed)==nextCompact)return;
    if(Enabled())LogTimingSummary();
    if(!detailed)listening=false;
    SetMode(detailed,nextCompact);
    PublishDisplaySnapshot();
}
void FrameworkEvent(int event){
    if(event==3)pageDrawn.store(false,std::memory_order_relaxed); // BeforeRender
    // Stage visibility changes for the render thread; never touch D3D11 queries
    // or attribution containers from UI/WndProc event callbacks.
    if(event==4){
        const bool drawn=pageDrawn.load(std::memory_order_relaxed);
        const bool brief=compactRequested.load(std::memory_order_relaxed)&&!drawn;
        RequestVisibility(drawn,brief);
    }
    if(event==2&&(full.load(std::memory_order_relaxed)||requestedFull.load(std::memory_order_relaxed)))
        RequestVisibility(false,compactRequested.load(std::memory_order_relaxed));
}
template<class T> bool Bind(HMODULE module,T& target,const char* name){
    target=reinterpret_cast<T>(GetProcAddress(module,name));
    return target!=nullptr;
}
}


void LoadUserSettings(){
    const auto& path=SettingsPath();
    const int cap=int(GetPrivateProfileIntW(L"Performance",L"MaxActiveBottles",0,path.c_str()));
    maxActiveBottles.store(unsigned(std::clamp(cap,0,256)),std::memory_order_relaxed);
    wchar_t wideMode[64]{};
    GetPrivateProfileStringW(L"Compatibility",L"Mode",L"",wideMode,UINT(std::size(wideMode)),path.c_str());
    if(!wideMode[0]){
        GetPrivateProfileStringW(L"Compatibility",L"CompatibilityMode",L"auto",wideMode,UINT(std::size(wideMode)),path.c_str());
    }
    char utf8[64]{};
    WideCharToMultiByte(CP_UTF8,0,wideMode,-1,utf8,int(sizeof(utf8)),nullptr,nullptr);
    requestedCompatibilityMode=utf8[0]?std::string(utf8):std::string("auto");
}
void RegisterFramework(){
    if(registered.load(std::memory_order_acquire))return;
    auto module=GetModuleHandleW(L"SKSEMenuFramework.dll");
    if(!module)return;
    float (*version)(){};
    if(!Bind(module,version,"GetMenuFrameworkVersion")||version()<3||
       !Bind(module,framework.section,"AddSectionItem")||!Bind(module,framework.hud,"RegisterHudElement")||
       !Bind(module,framework.events,"RegisterEventPriority")||!Bind(module,framework.text,"igTextUnformatted")||
       !Bind(module,framework.checkbox,"igCheckbox")||
       !Bind(module,framework.button,"igButton")||!Bind(module,framework.foreground,"igGetForegroundDrawList_Nil")||
       !Bind(module,framework.addText,"ImDrawList_AddText_Vec2")){
        spdlog::info("DBL performance overlay requires SKSE Menu Framework 3 HUD and page APIs");
        return;
    }
    LoadShortcut();
    framework.events(FrameworkEvent,0.f);
    framework.hud(RenderHud);
    framework.section("Dynamic Bottle Liquids SE/Performance",RenderPage);
    registered.store(true,std::memory_order_release);
}
void Present(unsigned instances){
    if(!registered.load(std::memory_order_acquire))return;
    trackedBottles=instances;
    if(pendingModeSync.exchange(false,std::memory_order_acq_rel)){
        Visibility(requestedFull.load(std::memory_order_relaxed),
                   requestedCompact.load(std::memory_order_relaxed));
    }
    if(pendingReset.exchange(false,std::memory_order_acq_rel)){
        Reset();
        PublishDisplaySnapshot();
    }
    if(!Enabled())return;
    CloseQueryFrame();
    Poll();
    static const double milliseconds=[](){LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000./f.QuadPart;}();
    for(unsigned i=0;i<4;++i){costs.CPU(i,cpuClock.ticks[i]*milliseconds);cpuClock.ticks[i]=0;}
    if(receiverTiming.sampled.load(std::memory_order_relaxed))++receiverTiming.frames;
    costs.Seal();
    receiverTiming.sampled.store(costs.Selected(),std::memory_order_relaxed);
    PublishDisplaySnapshot();
    if(costs.cpuFrames%300==0)LogTimingSummary();
}
