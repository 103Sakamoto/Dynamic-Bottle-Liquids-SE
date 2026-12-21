// Absence is sampled from the native world scene once per game frame. Shader
// extensions can supply lights outside these arrays, so they keep the full path.
struct ProjectionShadowLight {
    const RE::BSLight* source{};
    ProjectionLightSphere influence;
};

struct ProjectionLightFrame {
    const RE::ShadowSceneNode* scene{};
    uint64_t observed=~0ull;
    ProjectionLights lights=ProjectionLights::Unknown;
    std::array<ProjectionShadowLight,32> shadowLights{};
    size_t shadowLightCount{};
    bool shadowRangesComplete{};
};
thread_local ProjectionLightFrame projectionLightFrame;

// Snapshot live point lights from ShadowSceneNode's owning NiPointer<BSLight>
// arrays once per frame so BSRenderPass::sceneLights entries can be validated
// by pointer identity without dereferencing stale or pooled BSLight* pointers.
struct LivePointLightCache {
    const RE::ShadowSceneNode* scene{};
    uint64_t observed=~0ull;
    std::vector<LivePointLightEntry> lights;

    void Reset(){
        scene=nullptr;
        observed=~0ull;
        lights.clear();
    }

    std::span<const LivePointLightEntry> Snapshot(uint64_t currentFrame){
        static const auto& state=RE::BSShaderManager::State::GetSingleton();
        const auto* currentScene=state.shadowSceneNode[0];
        if(!currentScene||state.sceneGraph!=0){
            scene=nullptr;
            observed=currentFrame;
            lights.clear();
            return {};
        }
        if(observed==currentFrame&&scene==currentScene)return lights;
        scene=currentScene;
        observed=currentFrame;
        lights.clear();
        const auto& runtime=currentScene->GetRuntimeData();
        RE::BSSpinLockGuard lock(runtime.unk1A8);
        auto collect=[&](const auto& entries){
            for(const auto& entry:entries){
                const auto* bsl=entry.get();
                if(!bsl||!bsl->pointLight)continue;
                const auto* ni=bsl->light.get();
                if(!ni)continue;
                const float radius=ni->GetLightRuntimeData().radius.x;
                const auto& origin=ni->world.translate;
                if(!std::isfinite(radius)||!(radius>0.f)||
                   !std::isfinite(origin.x)||!std::isfinite(origin.y)||!std::isfinite(origin.z))continue;
                if(FindLivePointLight(lights,bsl))continue;
                lights.push_back({bsl,origin.x,origin.y,origin.z,radius});
            }
        };
        collect(runtime.activeLights);
        collect(runtime.unk148);
        collect(runtime.unk160);
        return lights;
    }
};
thread_local LivePointLightCache livePointLights;

bool CanCheckNativeProjectionLights(){
    static const bool available=[](){
        const auto frameworks=LoadedShaderFrameworks();
        return std::none_of(frameworks.begin(),frameworks.end(),[](HMODULE module){return module!=nullptr;})&&
            !GetModuleHandleW(L"ShadowLimitFix.dll")&&!GetModuleHandleW(L"LightLimitFix.dll");
    }();
    return available;
}

template<class Lights>
bool CollectProjectionShadowRanges(ProjectionLightFrame& sample,const Lights& lights){
    for(const auto& light:lights){
        if(!light||!light->pointLight)continue;
        const auto* source=&*light;
        const auto end=sample.shadowLights.begin()+sample.shadowLightCount;
        if(std::find_if(sample.shadowLights.begin(),end,[&](const auto& entry){return entry.source==source;})!=end)continue;
        const auto* node=source->light.get();
        if(!node||sample.shadowLightCount==sample.shadowLights.size())return false;
        const auto radius=node->GetLightRuntimeData().radius;
        const auto& world=node->world;
        const float scale=std::abs(world.scale);
        if(!std::isfinite(scale)||scale<=0.f||!std::isfinite(radius.x)||radius.x<=0.f||
           !std::isfinite(radius.y)||!std::isfinite(radius.z))return false;
        // The receiver uses radius.x. Include the largest axis and a possible
        // scale increase when proving that a bottle is outside the light.
        const auto& p=world.translate;
        const ProjectionLightSphere influence{p.x,p.y,p.z,std::max({radius.x,radius.y,radius.z})*std::max(1.f,scale)};
        if(!ValidProjectionLightSphere(influence))return false;
        sample.shadowLights[sample.shadowLightCount++]={source,influence};
    }
    return true;
}

ProjectionLights WorldProjectionLights(){
    if(!CanCheckNativeProjectionLights())return ProjectionLights::Unknown;
    static const auto& state=RE::BSShaderManager::State::GetSingleton();
    const auto* scene=state.shadowSceneNode[0];
    if(!scene||state.sceneGraph!=0)return ProjectionLights::Unknown;
    auto& sample=projectionLightFrame;
    if(sample.observed==frame&&sample.scene==scene)return sample.lights;

    const auto& runtime=scene->GetRuntimeData();
    // The pinned CommonLib calls activeShadowLights and lightQueueAdd by
    // their offsets (148 and 160). Check queued additions conservatively.
    static_assert(offsetof(RE::ShadowSceneNode::RUNTIME_DATA,unk148)==0x20);
    static_assert(offsetof(RE::ShadowSceneNode::RUNTIME_DATA,unk160)==0x38);
    RE::BSSpinLockGuard lock(runtime.unk1A8);
    const auto hasPoint=[](const auto& lights){
        return !lights.empty()&&std::any_of(lights.begin(),lights.end(),[](const auto& light){return light&&light->pointLight;});
    };
    const auto inOwning=[&](const RE::BSLight* candidate){
        const auto contains=[candidate](const auto& entries){
            return std::any_of(entries.begin(),entries.end(),[candidate](const auto& p){return p.get()==candidate;});
        };
        return candidate&&(contains(runtime.unk148)||contains(runtime.activeLights));
    };
    // shadowCasterLights holds raw non-owning pointers that can outlive removed lights.
    // Validate membership in owning NiPointer<BSLight> arrays before dereferencing.
    std::vector<const RE::BSLight*> liveShadowCasters;
    for(const auto* raw:runtime.shadowCasterLights){
        if(inOwning(raw)&&raw->pointLight)liveShadowCasters.push_back(raw);
    }
    sample.scene=scene;
    sample.observed=frame;
    sample.shadowLightCount=0;
    sample.shadowRangesComplete=false;
    if(hasPoint(runtime.unk160))sample.lights=ProjectionLights::Unknown;
    else if(hasPoint(runtime.unk148)||!liveShadowCasters.empty()){
        sample.lights=ProjectionLights::Shadow;
        sample.shadowRangesComplete=CollectProjectionShadowRanges(sample,runtime.unk148)&&
            CollectProjectionShadowRanges(sample,liveShadowCasters)&&sample.shadowLightCount>0;
    }
    else sample.lights=ProjectionLights::NoShadow;
    return sample.lights;
}

bool PassDeclaresProjectionShadow(const RE::BSRenderPass& pass){
    static_assert(offsetof(RE::BSRenderPass,unk20)==0x20);
    return static_cast<uint8_t>(pass.unk20)!=0;
}

bool SkipProjectionForNoShadow(const RE::BSRenderPass& pass,ProjectionLights lights,bool shadowDonor=false){
    if(lights!=ProjectionLights::NoShadow)return false;
    // The first byte is numShadowLights. A live pass takes precedence over
    // a scene snapshot, including if a light appeared during this frame.
    if(shadowDonor||PassDeclaresProjectionShadow(pass)||bottleProjection.HasReceiverLight(frame)){
        projectionLightFrame.lights=ProjectionLights::Unknown;
        return false;
    }
    return true;
}

bool CausticMayHaveLight(const RE::BSRenderPass* pass,ProjectionLights lights,const RE::NiTransform& pose,
                        const V4& body,bool shadowDonor){
    if(!pass||(pass->numLights&&!pass->sceneLights))return true;
    if(SkipProjectionForNoShadow(*pass,lights,shadowDonor))return false;
    // Live shadow inputs and incomplete scene lists take precedence.
    const auto& sample=projectionLightFrame;
    if(lights!=ProjectionLights::Shadow||PassDeclaresProjectionShadow(*pass)||shadowDonor||
       !sample.shadowRangesComplete||sample.observed!=frame||!sample.shadowLightCount||!(body.z>0.f))return true;
    // Enclose the shader's cavity and the receiver check's caster origin.
    const auto& p=pose.translate;
    const ProjectionLightSphere bottle{p.x,p.y,p.z,(std::abs(body.w)+body.x+body.z)*std::abs(pose.scale)};
    const auto end=sample.shadowLights.begin()+sample.shadowLightCount;
    return std::any_of(sample.shadowLights.begin(),end,
        [&](const auto& light){return ShadowLightMayReach(light.influence,bottle);});
}
