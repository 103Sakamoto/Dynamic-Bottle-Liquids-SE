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
        if(!opticalBuffers.compose(frame,mainScene,beforeUpscaling))return;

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
PostProcessingFn originalPostProcessing{};
template<BottleSceneBoundary Boundary>
void worldPostProcessing(RE::ImageSpaceManager* manager,uint32_t flags,RE::RENDER_TARGET target,void* params,bool enabled){
    if(auto* data=RE::BSGraphics::Renderer::GetRendererData())
        if(auto* main=data->renderTargets[RE::RENDER_TARGET::kMAIN].texture)
            resolveBottleScene(main,Boundary);
    originalPostProcessing(manager,flags,target,params,enabled);
}

void installWorldPostProcessingHook(){
    const auto& game=REL::Module::get();
    const auto version=game.version();
    const bool se=version==REL::Version{1,5,97,0};
    if(!se&&version!=REL::Version{1,6,1170,0})return;
    const auto owner=REL::IDDatabase::get().try_id2offset(se?100430:107148);
    if(!owner)return;
    const auto callsite=game.base()+*owner+(se?0x1F0:0x1E7);
    std::array<std::uint8_t,5> call{};
    if(!::ReadProcessMemory(::GetCurrentProcess(),reinterpret_cast<const void*>(callsite),call.data(),call.size(),nullptr)||
       call[0]!=0xE8)return;
    std::int32_t displacement{};
    std::memcpy(&displacement,call.data()+1,sizeof(displacement));
    auto entry=callsite+call.size()+displacement;

    const auto text=game.segment(REL::Segment::textx);
    if(entry>=text.address()&&entry-text.address()<text.size()&&::GetModuleHandleW(L"steam_api64.dll")){
        // The stock call follows volumetrics and precedes the first post-processing read of MAIN.
        // Hook only this world call. The callee can also be used by other render paths.
        SKSE::AllocTrampoline(14);
        originalPostProcessing=reinterpret_cast<PostProcessingFn>(entry);
        SKSE::GetTrampoline().write_call<5>(callsite,&worldPostProcessing<BottleSceneBoundary::WorldPostProcessing>);
        nativePostProcessingHookInstalled=true;
        SKSE::log::info("[DBL-HDR] Stock world post-processing hook installed");
        return;
    }
    HMODULE ownerModule{};
    auto moduleAt=[](std::uintptr_t address,HMODULE& module){
        return ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(address),&module)!=0;
    };
    if(!moduleAt(entry,ownerModule)){
        // CommonLib's 5-byte call uses a jump stub with an inline target.
        std::array<std::uint8_t,14> stub{};
        if(!::ReadProcessMemory(::GetCurrentProcess(),reinterpret_cast<const void*>(entry),stub.data(),stub.size(),nullptr)||
           stub[0]!=0xFF||stub[1]!=0x25||stub[2]||stub[3]||stub[4]||stub[5])return;
        std::memcpy(&entry,stub.data()+6,sizeof(entry));
        if(!moduleAt(entry,ownerModule))return;
    }
    // Theo's producer owns this call before it hands MAIN to Community Shaders.
    const bool theoProducer=ownerModule==::GetModuleHandleW(L"TheosRenderPipeline.dll");
    const auto frameworks=LoadedShaderFrameworks();
    if(!theoProducer&&std::find(frameworks.begin(),frameworks.end(),ownerModule)==frameworks.end())return;
    const auto* wrapper=theoProducer?"Theo's Render Pipeline":"Shader framework";

    // Chain the wrapper at its entry and leave the engine callsite alone.
    auto* hook=reinterpret_cast<void*>(entry);
    auto status=MH_CreateHook(hook,reinterpret_cast<void*>(&worldPostProcessing<BottleSceneBoundary::PreUpscaling>),
                               reinterpret_cast<void**>(&originalPostProcessing));
    if(status==MH_OK){
        status=MH_EnableHook(hook);
        if(status!=MH_OK)MH_RemoveHook(hook);
    }
    if(status!=MH_OK){
        SKSE::log::warn("[DBL-upscaling] Could not chain the {} post-processing wrapper: {}",wrapper,MH_StatusToString(status));
        return;
    }
    preUpscaleHookInstalled=true;
    SKSE::log::info("[DBL-upscaling] {} post-processing hook installed",wrapper);
}

void installHDRProbe(){
    REL::Relocation<std::uintptr_t> table{RE::VTABLE_ImageSpaceEffectHDR[0]};
    originalHDRRender=reinterpret_cast<HDRRenderFn>(table.write_vfunc(1,&hdrRender));
    SKSE::log::info("ImageSpaceEffectHDR::Render boundary hook installed");
}

