using VisualJson=nlohmann::json;
const std::filesystem::path& VisualDirectory(){
    static const auto path=[]{
        wchar_t base[32768]{};
        auto count=GetEnvironmentVariableW(L"LOCALAPPDATA",base,32768);
        if(!count||count>=32768)throw std::runtime_error("LOCALAPPDATA unavailable");
        return std::filesystem::path(base)/"SkyrimDBL"/"VisualSettings";
    }();
    return path;
}
std::unordered_map<std::string,Profile> visualOriginal;
std::optional<Profile> selectedVisual;
RE::NiPointer<RE::BSGeometry> selectedGeometry;
void ApplyVisual(Profile& p,const VisualJson& j){
    auto number=[&](const char* key,float fallback,float lo,float hi){
        if(!j.contains(key))return fallback;
        float n=j.at(key).get<float>();
        if(!std::isfinite(n)||n<lo||n>hi)throw std::runtime_error(key);
        return n;
    };
    auto& v=p.visual;
    v.nativeAlpha=number("Glass opacity",v.nativeAlpha,0,1);
    if(v.nativeAlpha>=0)p.glassOpacity=v.nativeAlpha;
    if(p.nativeGlassPrototype)v.shellRefraction=number("Glass refraction strength",v.shellRefraction,0,8);
    else p.glassRefractionScale=number("Glass refraction strength",p.glassRefractionScale,0,8);
    v.normalRefraction=number("Surface normal refraction",v.normalRefraction,0,4);

    v.highlight=number("Glass highlights",-1,0,4);
    v.surface.x=v.highlight>=0?v.highlight-1:0;
    v.surface.y=number("Show liquid",1,0,1)-1;
    v.surface.z=number("Show glass",1,0,1)-1;
    if(j.contains("Liquid opacity")){
        v.surface.w=1;p.liquidAlphaOverride=number("Liquid opacity",1,0,1);
    }
    v.light={number("Sun scattering",1,0,4)-1,number("Point scattering",1,0,4)-1,number("Backlighting",1,0,4)-1,number("Thickness shading",1,0,4)-1};
    v.samples=int(number("Sample cap",0,12,192));
    v.straight=int(number("Transmission mip",float(v.straight),0,4));v.bent=int(number("Refraction mip",float(v.bent),2,5));
    v.meniscus=number("Meniscus width",1,.1f,4);v.wet=number("Wet film",1,0,4);v.ripple=number("Ripples",1,0,4);
    p.color.x=number("Liquid red",p.color.x,0,4);p.color.y=number("Liquid green",p.color.y,0,4);p.color.z=number("Liquid blue",p.color.z,0,4);
    p.color.w=number("Absorption",p.color.w,0,8);p.liquidEmission=number("Liquid emission",p.liquidEmission,0,64);
    auto& s=p.settings;
    s.fill=FillHeightTuning::Adjust(s.base,p.designedFill,p.designedHeight,number("Fill offset points",0,-99,99));
    s.viscosity=number("Viscosity",s.viscosity,0,100);s.gain*=number("Slosh",1,0,4);
    s.shakingBubbles*=number("Bubbles",1,0,1);s.foamStrength*=number("Foam",1,0,1);
    nuka::Motion m{};m.lastUp={0,0,1};p.distant=nuka::Simulate(s,m,{}, {0,0,1},0,false);
}

struct VisualUiProfileInfo {
    bool valid=false,nativeGlassPrototype=false,shieldWetParticles=false,authoredGlass=false,liquidOpaque=false;
    float nativeAlpha=-1.f,glassOpacity=.4f,liquidAlphaOverride=0.f,viscosity=1.f;
    V4 color{};
    float liquidEmission=0.f,shellRefraction=0.f,glassRefractionScale=1.f,normalRefraction=1.f;
    int straight=-1,bent=0,refractionMip=0;
};
struct VisualProjectionSnapshot {
    std::size_t shadowMasks=0,nativeShadows=0,caustics=0;
};

std::mutex visualMutex;
VisualJson savedVisual=VisualJson::object(),draftVisual=VisualJson::object(),previewDistances=VisualJson::object();
std::string selectedName,visualStatus;
bool compareOriginal=false;
VisualUiProfileInfo uiSelectedInfo{};
DistanceTuning uiDistances{};
VisualProjectionSnapshot uiProjectionStats{};
bool pendingVisualPreview=false,pendingVisualSave=false,pendingDistanceApply=false;
std::string pendingSavedName;
VisualJson pendingSavedDraft=VisualJson::object();

VisualUiProfileInfo CaptureVisualUiInfo(const Profile& authored,bool currentOpaque){
    VisualUiProfileInfo info{};
    info.valid=true;
    info.nativeGlassPrototype=authored.nativeGlassPrototype;
    info.shieldWetParticles=authored.shieldWetParticles;
    info.authoredGlass=authored.authoredGlass;
    info.liquidOpaque=currentOpaque;
    info.nativeAlpha=authored.visual.nativeAlpha;
    info.glassOpacity=authored.glassOpacity;
    info.liquidAlphaOverride=authored.liquidAlphaOverride;
    info.viscosity=authored.settings.viscosity;
    info.color=authored.color;
    info.liquidEmission=authored.liquidEmission;
    info.shellRefraction=authored.visual.shellRefraction;
    info.glassRefractionScale=authored.glassRefractionScale;
    info.normalRefraction=authored.visual.normalRefraction;
    info.straight=authored.visual.straight;
    info.bent=authored.visual.bent;
    info.refractionMip=authored.refractionMip;
    return info;
}

const Profile& AuthoredVisual(const std::string& name){
    auto i=visualOriginal.find(name);
    return i==visualOriginal.end()?profiles.at(name):i->second;
}
void InvalidateInstancePosesForProfile(std::string_view targetName){
    for(auto& [geom,inst]:instances){
        if(!geom)continue;
        if(!targetName.empty()&&FindBottleProfile(profiles,geom->name.c_str())!=&profiles.at(std::string(targetName))&&
           std::string_view(geom->name.c_str())!=targetName)continue;
        inst.schedule.zeroTimeCached=false;
        inst.hasPose=false;
        inst.restingProfile=nullptr;
    }
}
void ApplySaved(const std::string& name,const VisualJson& values){
    auto it=profiles.find(name);
    if(it==profiles.end())return;
    auto& target=it->second;
    auto result=AuthoredVisual(name);
    if(!values.empty())ApplyVisual(result,values);
    visualOriginal.try_emplace(name,target);
    target=std::move(result);
}
void ReadVisualDistances(const VisualJson& values,DistanceTuning& settings){
    settings=DistanceTuning{};
    for(size_t i=0;i<settings.names.size();++i){
        auto key=settings.names[i];if(!values.contains(key))continue;
        auto value=values.at(key).get<float>();
        if(!std::isfinite(value)||value<0||value>16384)throw std::runtime_error(key);
        settings.ranges[i]={value>0,.75f*value,value};
    }
}
void LoadSavedVisual(){
    for(auto& [name,p]:profiles){
        if(name.starts_with("DBL_SSE_TMDWinery_")){
            p.visual.nativeAlpha=p.glassOpacity=.9f;
            p.visual.shellRefraction=3;
            p.visual.straight=2;
        }else if(name.starts_with("DBL_SSE_XMead_")){
            p.visual.bent=3;
            p.visual.light.x=0;
        }
    }
    try{
        auto path=VisualDirectory()/"profiles.json";
        if(std::filesystem::exists(path)){
            std::ifstream input(path);
            if(!input)throw std::runtime_error("Cannot open saved visual settings");
            auto values=VisualJson::parse(input);
            if(!values.is_object())throw std::runtime_error("expected profile list");
            auto loadedSaved=VisualJson::object();
            if(values.contains("$distances")){
                try{
                    ReadVisualDistances(values.at("$distances"),distanceTuning);
                    loadedSaved["$distances"]=values.at("$distances");
                }catch(const std::exception& e){SKSE::log::warn("Visual distance settings load: {}",e.what());}
            }
            for(const auto& [name,entry]:values.items()){
                if(name=="$distances")continue;
                if(!profiles.contains(name)){loadedSaved[name]=entry;continue;}
                try{
                    ApplySaved(name,entry);
                    loadedSaved[name]=entry;
                }catch(const std::exception& e){SKSE::log::warn("Visual settings load [{}]: {}",name,e.what());}
            }
            std::lock_guard lock(visualMutex);
            savedVisual=std::move(loadedSaved);
        }
    }catch(const std::exception& e){SKSE::log::warn("Visual settings load: {}",e.what());}
    std::lock_guard lock(visualMutex);
    uiDistances=distanceTuning;
}
void BuildSelectedVisualRenderThread(const std::string& name,const VisualJson& draft,bool compareAuthored){
    if(name.empty()||!profiles.contains(name)){selectedVisual.reset();return;}
    auto p=AuthoredVisual(name);
    if(!compareAuthored&&!draft.empty())ApplyVisual(p,draft);
    selectedVisual=std::move(p);
    if(selectedGeometry){
        if(auto it=instances.find(selectedGeometry.get());it!=instances.end()){
            it->second.schedule.zeroTimeCached=false;
            it->second.hasPose=false;
            it->second.restingProfile=nullptr;
        }
    }
}
void ResetVisualSelection(){
    selectedGeometry.reset();
    selectedVisual.reset();
    std::lock_guard lock(visualMutex);
    selectedName.clear();
    uiSelectedInfo={};
    pendingVisualPreview=false;
    pendingVisualSave=false;
}
void SelectHeld(RE::BSGeometry* g){
    if(g==selectedGeometry.get()||!GrabbedBottle(g))return;
    const std::string candidateName=g->name.c_str();
    if(!profiles.contains(candidateName))return;
    selectedGeometry.reset(g);
    VisualJson initialDraft;
    {
        std::lock_guard lock(visualMutex);
        selectedName=candidateName;
        draftVisual=savedVisual.value(selectedName,VisualJson::object());
        initialDraft=draftVisual;
        compareOriginal=false;
        visualStatus.clear();
        pendingVisualPreview=false;
    }
    BuildSelectedVisualRenderThread(candidateName,initialDraft,false);
    const auto& authored=AuthoredVisual(candidateName);
    const bool opaque=selectedVisual&&selectedVisual->LiquidOpaque();
    std::lock_guard lock(visualMutex);
    if(selectedName==candidateName)uiSelectedInfo=CaptureVisualUiInfo(authored,opaque);
}
void DrainVisualUpdates(std::size_t shadowMasks,std::size_t nativeShadows,std::size_t caustics){
    bool doPreview=false,doSave=false,doDistance=false,compareAuthored=false;
    std::string activeName,saveName;
    VisualJson draftCopy,saveDraft;
    DistanceTuning nextDistances;
    {
        std::lock_guard lock(visualMutex);
        uiProjectionStats={shadowMasks,nativeShadows,caustics};
        if(!pendingVisualPreview&&!pendingVisualSave&&!pendingDistanceApply)return;
        doDistance=pendingDistanceApply;
        if(doDistance)nextDistances=uiDistances;
        pendingDistanceApply=false;

        doSave=pendingVisualSave;
        if(doSave){saveName=pendingSavedName;saveDraft=pendingSavedDraft;}
        pendingVisualSave=false;

        doPreview=pendingVisualPreview||doSave;
        if(doPreview){activeName=selectedName;draftCopy=draftVisual;compareAuthored=compareOriginal;}
        pendingVisualPreview=false;
    }
    if(doDistance)distanceTuning=nextDistances;
    if(doSave&&!saveName.empty()&&profiles.contains(saveName)){
        try{
            ApplySaved(saveName,saveDraft);
            InvalidateInstancePosesForProfile(saveName);
        }catch(const std::exception& e){
            std::lock_guard lock(visualMutex);
            visualStatus=e.what();
        }
    }
    if(doPreview&&!activeName.empty()&&profiles.contains(activeName)){
        try{
            BuildSelectedVisualRenderThread(activeName,draftCopy,compareAuthored);
            const auto& authored=AuthoredVisual(activeName);
            const bool opaque=selectedVisual&&selectedVisual->LiquidOpaque();
            std::lock_guard lock(visualMutex);
            if(selectedName==activeName)uiSelectedInfo=CaptureVisualUiInfo(authored,opaque);
        }catch(const std::exception& e){
            std::lock_guard lock(visualMutex);
            visualStatus=e.what();
        }
    }
}
void SaveVisualLocked(){
    auto values=savedVisual;
    if(draftVisual.empty())values.erase(selectedName);else values[selectedName]=draftVisual;
    auto distances=values.value("$distances",VisualJson::object());
    distances.update(previewDistances);if(!distances.empty())values["$distances"]=distances;
    auto dir=VisualDirectory();std::filesystem::create_directories(dir);
    auto path=dir/"profiles.json";auto tmp=dir/"profiles.tmp";
    {std::ofstream out;out.exceptions(std::ios::failbit|std::ios::badbit);out.open(tmp);out<<values.dump(2);out.close();}
    if(!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("Could not replace saved settings");
    pendingSavedName=selectedName;
    pendingSavedDraft=draftVisual;
    pendingVisualSave=true;
    pendingVisualPreview=true;
    savedVisual=std::move(values);previewDistances=VisualJson::object();visualStatus="Saved for all bottles using this profile.";
}
struct VisualMenuAPI {
    struct Size {float x,y;};
    void (*text)(const char*,const char*){};
    bool (*slide)(const char*,float*,float,float,const char*,int){};
    bool (*button)(const char*,Size){};
    bool (*header)(const char*,int){};
} menu;
void VisualPage(){
    std::lock_guard lock(visualMutex);
    try{
        if(menu.header("Bottle shadows and caustics",0)){
            const auto text=std::format("Shadow mask draws: {}   Native shadows: {}   Caustic draws: {}",
                uiProjectionStats.shadowMasks,uiProjectionStats.nativeShadows,uiProjectionStats.caustics);
            menu.text(text.c_str(),nullptr);
        }
        if(!uiSelectedInfo.valid||selectedName.empty()){menu.text("Grab a patched bottle in the world to start tuning.",nullptr);return;}
        menu.text(selectedName.c_str(),nullptr);
        if(menu.button(compareOriginal?"Resume preview":"Compare authored",{0,0})){compareOriginal=!compareOriginal;pendingVisualPreview=true;}
        if(menu.button("Save for this bottle profile",{0,0}))SaveVisualLocked();
        if(menu.button("Reload saved values",{0,0})){draftVisual=savedVisual.value(selectedName,VisualJson::object());compareOriginal=false;pendingVisualPreview=true;visualStatus="Loaded.";}
        if(menu.button("Reset preview to authored values",{0,0})){draftVisual=VisualJson::object();compareOriginal=false;pendingVisualPreview=true;visualStatus="Preview reset. Save to remove the profile override.";}
        menu.text(visualStatus.c_str(),nullptr);
        const auto& p=uiSelectedInfo;
        auto slide=[&](const char* key,float initial,float lo,float hi,bool integral=false){
            float v=draftVisual.value(key,initial);
            const char* label=std::string_view(key)=="Transmission mip"?"Glass transmission mip":std::string_view(key)=="Refraction mip"?"Liquid refraction mip":key;
            if(menu.slide(label,&v,lo,hi,integral?"%.0f":"%.2f",0)){
                draftVisual[key]=integral?std::round(std::clamp(v,lo,hi)):std::clamp(v,lo,hi);
                compareOriginal=false;pendingVisualPreview=true;visualStatus="Live preview";
            }
        };
        if(menu.header("Glass and liquid",32)){
            if(!p.nativeGlassPrototype||p.shieldWetParticles||p.authoredGlass)slide("Glass opacity",p.nativeAlpha>=0?p.nativeAlpha:(p.shieldWetParticles?.85f:p.glassOpacity),0,1);
            slide("Liquid opacity",p.liquidAlphaOverride,0,1);
            if(!p.liquidAlphaOverride&&!draftVisual.contains("Liquid opacity"))menu.text("Authored liquid opacity varies with depth.",nullptr);
            slide("Fill offset points",0,-99,99);slide("Viscosity",p.viscosity,0,100);
            slide("Liquid red",p.color.x,0,4);slide("Liquid green",p.color.y,0,4);slide("Liquid blue",p.color.z,0,4);
            slide("Liquid emission",p.liquidEmission,0,64);
        }
        if(menu.header("Optics and lighting",0)){
            slide("Glass refraction strength",p.nativeGlassPrototype?p.shellRefraction:p.glassRefractionScale,0,8);
            slide("Surface normal refraction",p.normalRefraction,0,4);

            if(!p.nativeGlassPrototype||p.shieldWetParticles)slide("Glass highlights",1,0,4);
            slide("Transmission mip",float(p.straight>=0?p.straight:(p.nativeGlassPrototype?0:p.refractionMip)),0,4,true);
            const bool currentOpaque=draftVisual.contains("Liquid opacity")?draftVisual.at("Liquid opacity").get<float>()==1.f:p.liquidOpaque;
            if(!currentOpaque)slide("Refraction mip",float(p.bent>0?p.bent:std::max(2,p.refractionMip+1)),2,5,true);
            else menu.text("Liquid refraction mip: inactive at 100% opacity.",nullptr);
            slide("Sun scattering",1,0,4);slide("Point scattering",1,0,4);slide("Backlighting",1,0,4);slide("Thickness shading",1,0,4);slide("Absorption",p.color.w,0,8);
        }
        if(menu.header("Surface and motion",0)){
            slide("Meniscus width",1,.1f,4);slide("Slosh",1,0,4);slide("Ripples",1,0,4);
            slide("Bubbles",1,0,1);slide("Foam",1,0,1);slide("Wet film",1,0,4);
        }
        if(menu.header("Visibility and quality",0)){
            slide("Sample cap",float(dblui::TraceSampleCap()),12,192,true);
            slide("Show glass",1,0,1,true);slide("Show liquid",1,0,1,true);
        }
        if(menu.header("Scene-wide effect distances",0)){
            menu.text("End distance in game units. Zero keeps the effect active at any distance.",nullptr);
            for(size_t i=0;i<uiDistances.names.size();++i){
                auto& range=uiDistances.ranges[i];float end=range.enabled?range.end:0;
                auto key=uiDistances.names[i];
                if(menu.slide(key,&end,0,16384,"%.0f",0)){
                    end=std::round(std::clamp(end,0.f,16384.f));
                    range={end>0,.75f*end,end};
                    previewDistances[key]=end;
                    pendingDistanceApply=true;
                    visualStatus="Global distance preview. Save to keep it.";
                }
            }
            if(menu.button("Reload saved distances",{0,0})){
                previewDistances=VisualJson::object();
                ReadVisualDistances(savedVisual.value("$distances",VisualJson::object()),uiDistances);
                pendingDistanceApply=true;
            }
        }
    }catch(const std::exception& e){visualStatus=e.what();}
}
void RegisterVisualMenu(){
    auto dll=GetModuleHandleW(L"SKSEMenuFramework.dll");if(!dll)return;
    auto bind=[&](auto& fn,const char* name){fn=reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(dll,name));return fn!=nullptr;};
    void (*section)(const char*,void(*)()){};
    if(bind(section,"AddSectionItem")&&bind(menu.text,"igTextUnformatted")&&bind(menu.slide,"igSliderFloat")&&bind(menu.button,"igButton")&&bind(menu.header,"igCollapsingHeader_TreeNodeFlags"))
        section("Dynamic Bottle Liquids SE/Visual tuning",VisualPage);
}
