// Resolve the scene recorded by DBL before post-processing consumes it.
using HDRRenderFn=void(*)(RE::ImageSpaceEffect*,RE::BSTriShape*,RE::ImageSpaceEffectParam*);
HDRRenderFn originalHDRRender{};
bool preUpscaleHookInstalled=false;
bool nativePostProcessingHookInstalled=false;

enum class BottleSceneBoundary { HDR, WorldPostProcessing, PreUpscaling };

// HDR entry may have no OM output yet. Resolve the declared MAIN scene rather
// than treating an unbound output as a different render target.
ID3D11Resource* verifiedHDRMain(RE::ImageSpaceEffect* effect){
    if(!effect)return nullptr;
    auto* data=RE::BSGraphics::Renderer::GetRendererData();
    if(!data)return nullptr;
    auto* main=data->renderTargets[RE::RENDER_TARGET::kMAIN].texture;
    if(!main)return nullptr;
    for(auto* texture:effect->effectTextures)
        if(texture&&texture->renderTarget==RE::RENDER_TARGET::kMAIN)return main;
    return nullptr;
}
void resolveBottleScene(ID3D11Resource* mainScene,BottleSceneBoundary boundary){
    const bool beforeUpscaling=boundary==BottleSceneBoundary::PreUpscaling;
    dblui::CPUCost compositionCPU(dblui::CPUStage::Compose);
    try{
        if(mainScene)if(auto* renderer=RE::BSGraphics::Renderer::GetRendererData())
            tmdReflections.DrawPending(reinterpret_cast<ID3D11DeviceContext*>(renderer->context),mainScene,nullptr);
        // With the stock world hook installed, an individual HDR effect cannot rearm late replay.
        if((boundary!=BottleSceneBoundary::HDR||!nativePostProcessingHookInstalled)&&
           opticalBuffers.observeHDRBoundary(frame,mainScene!=nullptr))
            SKSE::log::info("[DBL-HDR-recovered] Verified MAIN boundary returned; shared rendering resumes next frame");
        const auto draws=opticalBuffers.draws;
        if(spdlog::default_logger()->should_log(spdlog::level::debug)&&
           mainScene&&opticalBuffers.prepared==frame&&(draws||opticalBuffers.particleDraws)){
            static double nextReport=0;
            const auto reject=opticalBuffers.particleRejection.empty()?std::string_view("none recorded"):opticalBuffers.particleRejection;
            const auto time=now();
            if(time>=nextReport){
                nextReport=time+5;
                SKSE::log::debug("[DBL-smoke] frame={} probes={} early_batches={} early_draws={} queued_at_post={} last_rejection={} requested_depth_batches={}",
                    frame,opticalBuffers.particleProbes,opticalBuffers.particleBatches,opticalBuffers.particleDraws,draws,reject,
                    opticalBuffers.particleRequestedDepthBatches);
            }
        }
        if(!opticalBuffers.compose(frame,mainScene,beforeUpscaling,runtimeCompat.AllowPartialColorCopy()))return;

        const auto& viewport=opticalBuffers.producerViewport;
        static float previousWidth=0,previousHeight=0;
        if(beforeUpscaling&&(viewport.Width!=previousWidth||viewport.Height!=previousHeight)){
            previousWidth=viewport.Width;
            previousHeight=viewport.Height;
            SKSE::log::info("[DBL-upscaling] Replayed {} bottle draws at {}x{} in MAIN ({}x{}) before upscaling",
                draws,viewport.Width,viewport.Height,opticalBuffers.width,opticalBuffers.height);
        }
        if(boundary==BottleSceneBoundary::WorldPostProcessing){
            static bool reported=false;
            if(!reported){
                reported=true;
                SKSE::log::info("[DBL-HDR] Replayed {} bottle draws at the stock MAIN post-processing boundary",draws);
            }
        }
        static double nextReport=0;
        if(dblui::Enabled()&&now()>=nextReport){
            nextReport=now()+5;
            SKSE::log::info("[DBL-optical-path] mode={} frame={} bottle_draws={} shared_scene_snapshots={} before_HDR=true before_upscaling={} capture={} native_buffer_transfers={} borrowed_depth={}",
                forwardDraws.enabled?"forward":"optical-buffers",frame,draws,forwardDraws.enabled?1:0,beforeUpscaling,
                forwardDraws.lastPacked?"packed":"legacy",forwardDraws.lastTransfers,forwardDraws.snapshot.usingNativeDepth);
        }
    }catch(const std::exception& e){
        if(forwardDraws.enabled){forwardDraws.enabled=false;opticalBuffers.reset();SKSE::log::error("Forward resolve failed; using separate optical buffers next frame: {}",e.what());}
        else {opticalBuffers.failed=true;SKSE::log::error("Late optical composition failed; immediate fallback from next frame: {}",e.what());}
    }
}
void hdrRender(RE::ImageSpaceEffect* effect,RE::BSTriShape* shape,RE::ImageSpaceEffectParam* params){
    resolveBottleScene(verifiedHDRMain(effect),BottleSceneBoundary::HDR);
    originalHDRRender(effect,shape,params);
}

using PostProcessingFn=void(*)(RE::ImageSpaceManager*,uint32_t,RE::RENDER_TARGET,void*,bool);
PostProcessingFn originalStockPostProcessing{};
PostProcessingFn originalWrapperPostProcessing{};
std::uintptr_t postProcessingCallsite{};
std::uintptr_t installedStockPostProcessingTarget{};
bool postProcessingRechecked=false;

void stockWorldPostProcessing(RE::ImageSpaceManager* manager,uint32_t flags,RE::RENDER_TARGET target,void* params,bool enabled){
    if(!preUpscaleHookInstalled){
        if(auto* data=RE::BSGraphics::Renderer::GetRendererData())
            if(auto* main=data->renderTargets[RE::RENDER_TARGET::kMAIN].texture)
                resolveBottleScene(main,BottleSceneBoundary::WorldPostProcessing);
    }
    originalStockPostProcessing(manager,flags,target,params,enabled);
}

void preUpscaleWorldPostProcessing(RE::ImageSpaceManager* manager,uint32_t flags,RE::RENDER_TARGET target,void* params,bool enabled){
    if(auto* data=RE::BSGraphics::Renderer::GetRendererData())
        if(auto* main=data->renderTargets[RE::RENDER_TARGET::kMAIN].texture)
            resolveBottleScene(main,BottleSceneBoundary::PreUpscaling);
    originalWrapperPostProcessing(manager,flags,target,params,enabled);
}

bool IsRegisteredEngineFunction(std::uintptr_t address,std::size_t ownerOffset){
    const auto& game=REL::Module::get();
    if(address<=game.base())return false;
    const auto rva=static_cast<std::uint64_t>(address-game.base());
    if(rva==0||rva==ownerOffset)return false;
    static const REL::IDDatabase::Offset2ID o2i;
    const auto it=std::lower_bound(o2i.begin(),o2i.end(),rva,
        [](const auto& lhs,std::uint64_t rhs){return lhs.offset<rhs;});
    return it!=o2i.end()&&it->offset==rva&&it->id!=(std::numeric_limits<std::uint64_t>::max)();
}

bool ReadCallRel32Target(std::uintptr_t callsite,std::uintptr_t& outEntry){
    std::array<std::uint8_t,5> call{};
    if(!::ReadProcessMemory(::GetCurrentProcess(),reinterpret_cast<const void*>(callsite),call.data(),call.size(),nullptr)||
       call[0]!=0xE8)return false;
    std::int32_t displacement{};
    std::memcpy(&displacement,call.data()+1,sizeof(displacement));
    outEntry=callsite+call.size()+displacement;
    return true;
}

bool TryChainPostProcessingWrapper(std::uintptr_t entry){
    if(preUpscaleHookInstalled)return true;
    HMODULE ownerModule{};
    auto moduleAt=[](std::uintptr_t address,HMODULE& module){
        return ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(address),&module)!=0;
    };
    if(!moduleAt(entry,ownerModule)){
        // CommonLib's 5-byte call uses a jump stub with an inline target.
        std::array<std::uint8_t,14> stub{};
        if(!::ReadProcessMemory(::GetCurrentProcess(),reinterpret_cast<const void*>(entry),stub.data(),stub.size(),nullptr)||
           stub[0]!=0xFF||stub[1]!=0x25||stub[2]||stub[3]||stub[4]||stub[5])return false;
        std::memcpy(&entry,stub.data()+6,sizeof(entry));
        if(!moduleAt(entry,ownerModule))return false;
    }
    const bool theoProducer=ownerModule&&ownerModule==::GetModuleHandleW(L"TheosRenderPipeline.dll");
    const bool puredarkUpscaler=ownerModule&&(ownerModule==::GetModuleHandleW(L"SkyrimUpscaler.dll")||
                                              ownerModule==::GetModuleHandleW(L"UpscalerBasePlugin.dll"));
    const auto frameworks=LoadedShaderFrameworks();
    const bool shaderFramework=ownerModule&&std::find(frameworks.begin(),frameworks.end(),ownerModule)!=frameworks.end();
    if(!theoProducer&&!puredarkUpscaler&&!shaderFramework)return false;
    const auto* wrapper=theoProducer?"Theo's Render Pipeline":(puredarkUpscaler?"Skyrim Upscaler":"Shader framework");

    // Chain the wrapper at its entry and leave the engine callsite alone.
    auto* hook=reinterpret_cast<void*>(entry);
    auto status=MH_CreateHook(hook,reinterpret_cast<void*>(&preUpscaleWorldPostProcessing),
                               reinterpret_cast<void**>(&originalWrapperPostProcessing));
    if(status==MH_OK){
        status=MH_EnableHook(hook);
        if(status!=MH_OK)MH_RemoveHook(hook);
    }
    if(status!=MH_OK){
        SKSE::log::warn("[DBL-upscaling] Could not chain the {} post-processing wrapper: {}",wrapper,MH_StatusToString(status));
        return false;
    }
    preUpscaleHookInstalled=true;
    communityLighting.reuseOnUpscaling=true;
    SKSE::log::info("[DBL-upscaling] {} post-processing hook installed",wrapper);
    return true;
}

void installWorldPostProcessingHook(){
    const auto& game=REL::Module::get();
    const auto version=game.version();
    const bool se=version==REL::Version{1,5,97,0};
    const bool ae=version==REL::Version{1,6,640,0}||version==REL::Version{1,6,659,0}||
                  version==REL::Version{1,6,1170,0}||version==REL::Version{1,6,1179,0}||
                  version==REL::Version{1,7,104,0};
    if(!se&&!ae)return;
    const auto owner=REL::IDDatabase::get().try_id2offset(se?100430:107148);
    if(!owner)return;
    const auto callsite=game.base()+*owner+(se?0x1F0:0x1E7);
    std::uintptr_t entry{};
    if(!ReadCallRel32Target(callsite,entry))return;
    postProcessingCallsite=callsite;

    const auto text=game.segment(REL::Segment::textx);
    if(entry>=text.address()&&entry-text.address()<text.size()){
        if(!IsRegisteredEngineFunction(entry,*owner)){
            SKSE::log::warn("[DBL-HDR] Skipping world post-processing hook: unverified in-module target 0x{:X}",entry-game.base());
            return;
        }
        // The stock call follows volumetrics and precedes the first post-processing read of MAIN.
        // Hook only this world call. The callee can also be used by other render paths.
        originalStockPostProcessing=reinterpret_cast<PostProcessingFn>(entry);
        SKSE::GetTrampoline().write_call<5>(callsite,&stockWorldPostProcessing);
        ReadCallRel32Target(callsite,installedStockPostProcessingTarget);
        nativePostProcessingHookInstalled=true;
        SKSE::log::info("[DBL-HDR] Stock world post-processing hook installed");
        return;
    }
    TryChainPostProcessingWrapper(entry);
}

void recheckWorldPostProcessingHook(){
    if(postProcessingRechecked)return;
    postProcessingRechecked=true;
    if(preUpscaleHookInstalled||!postProcessingCallsite)return;
    std::uintptr_t currentEntry{};
    if(!ReadCallRel32Target(postProcessingCallsite,currentEntry))return;
    if(nativePostProcessingHookInstalled&&currentEntry==installedStockPostProcessingTarget)return;
    TryChainPostProcessingWrapper(currentEntry);
}

void installHDRProbe(){
    REL::Relocation<std::uintptr_t> table{RE::VTABLE_ImageSpaceEffectHDR[0]};
    originalHDRRender=reinterpret_cast<HDRRenderFn>(reinterpret_cast<std::uintptr_t*>(table.address())[1]);
    table.write_vfunc(1,&hdrRender);
    SKSE::log::info("ImageSpaceEffectHDR::Render boundary hook installed");
}

