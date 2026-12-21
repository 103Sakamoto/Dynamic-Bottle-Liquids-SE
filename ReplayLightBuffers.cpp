#include "ReplayLightBuffers.h"
#include "NativeD3D11.h"

#include <d3d11on12.h>
#include <MinHook.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <Windows.h>

namespace {
struct Hook {
    unsigned slot;
    void* replacement;
    void** original;
    void* target{};
};

bool NativeEntry(void* address) noexcept {
    return dbl::native_d3d11::OwnsAddress(address);
}
}

struct ReplayLightBuffers::Hooks {
    static inline std::atomic<ReplayLightBuffers*> installed{};

    // Argument selection is separate from the typed ABI thunks below. Every
    // relevant writer holds the native context's recursive lock through enqueue.
    template<unsigned Slot,class Return,class... Args>
    struct Entry {
        using Method=Return(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,Args...);
        static inline Method original{};
        static Return STDMETHODCALLTYPE Call(ID3D11DeviceContext* context,Args... args){
            auto* owner=installed.load(std::memory_order_acquire);
            if(owner&&owner->armed.load(std::memory_order_acquire)&&context==owner->native.Get()){
                auto lock=owner->Acquire(context);
                Before(*owner,args...);
                return original(context,args...);
            }
            return original(context,args...);
        }
        static Hook Descriptor(){return {Slot,reinterpret_cast<void*>(&Call),reinterpret_cast<void**>(&original)};}

    private:
        static void Before(ReplayLightBuffers& owner,Args... args) noexcept{
            if(!owner.Borrowed())return;
            if constexpr(Slot==34||Slot==68){
                // CS and OM cannot dispatch writes without an output binding.
                // A held full-range pixel SRV excludes a pre-existing UAV.
                Bind(owner,args...);
            }else if constexpr(Slot==58||Slot==131){
                owner.BeforeUnknownWrite();
            }else{
                Write(owner,args...);
            }
        }
        static void Bind(ReplayLightBuffers& owner,UINT,UINT count,ID3D11UnorderedAccessView* const* views,const UINT*) noexcept{
            owner.BeforeBind(count,views);
        }
        static void Bind(ReplayLightBuffers& owner,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*,
            UINT,UINT count,ID3D11UnorderedAccessView* const* views,const UINT*) noexcept{
            owner.BeforeBind(count,views);
        }
        template<class Target,class... Tail>
        static void Write(ReplayLightBuffers& owner,Target* target,Tail...) noexcept{owner.BeforeWrite(target);}
    };

    // ID3D11DeviceContext1 vtable slots from the Windows SDK. This is the
    // mutation surface for private default buffers with SRV/UAV binds only.
    static std::array<Hook,17> All(){
        return {{
            Entry<14,HRESULT,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*>::Descriptor(),
            Entry<34,void,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*,UINT,UINT,ID3D11UnorderedAccessView* const*,const UINT*>::Descriptor(),
            Entry<46,void,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*>::Descriptor(),
            Entry<47,void,ID3D11Resource*,ID3D11Resource*>::Descriptor(),
            Entry<48,void,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT>::Descriptor(),
            Entry<49,void,ID3D11Buffer*,UINT,ID3D11UnorderedAccessView*>::Descriptor(),
            Entry<51,void,ID3D11UnorderedAccessView*,const UINT*>::Descriptor(),
            Entry<52,void,ID3D11UnorderedAccessView*,const FLOAT*>::Descriptor(),
            Entry<58,void,ID3D11CommandList*,BOOL>::Descriptor(),
            Entry<68,void,UINT,UINT,ID3D11UnorderedAccessView* const*,const UINT*>::Descriptor(),
            Entry<115,void,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*,UINT>::Descriptor(),
            Entry<116,void,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT,UINT>::Descriptor(),
            Entry<117,void,ID3D11Resource*>::Descriptor(),
            Entry<118,void,ID3D11View*>::Descriptor(),
            Entry<131,void,ID3DDeviceContextState*,ID3DDeviceContextState**>::Descriptor(),
            Entry<132,void,ID3D11View*,const FLOAT*,const D3D11_RECT*,UINT>::Descriptor(),
            Entry<133,void,ID3D11View*,const D3D11_RECT*,UINT>::Descriptor(),
        }};
    }
    static inline std::array<Hook,17> entries{};
};

ReplayLightBuffers::~ReplayLightBuffers() noexcept{
    armed.store(false,std::memory_order_release);
    ReplayLightBuffers* expected=this;
    Hooks::installed.compare_exchange_strong(expected,nullptr,std::memory_order_acq_rel);
}

bool ReplayLightBuffers::Install(ID3D11DeviceContext* context,ID3D11DeviceContext1* ranged) noexcept{
    if(attempted)return Available(context);
    attempted=true;
    if(Hooks::installed.load(std::memory_order_acquire)){
        status="a native context is already registered";
        return false;
    }
    if(!context||static_cast<ID3D11DeviceContext*>(ranged)!=context||
       context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE){
        status="wrapped or missing immediate context";
        return false;
    }
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate;
    context->GetDevice(&device);
    Microsoft::WRL::ComPtr<ID3D11On12Device> interop;
    if(device&&SUCCEEDED(device.As(&interop))){
        status="D3D11-on-12 resource ownership requires snapshots";
        return false;
    }
    if(device)device->GetImmediateContext(&immediate);
    Microsoft::WRL::ComPtr<ID3D11Multithread> nativeLock;
    if(immediate.Get()!=context||!dbl::native_d3d11::OwnsObject(context)||
       !dbl::native_d3d11::OwnsObject(device.Get())||FAILED(context->QueryInterface(IID_PPV_ARGS(&nativeLock)))){
        status="native device ownership is unverified";
        return false;
    }
    auto** table=*reinterpret_cast<void***>(ranged);
    auto hooks=Hooks::All();
    for(std::size_t i=0;i<hooks.size();++i){
        auto& hook=hooks[i];
        hook.target=table[hook.slot];
        if(!NativeEntry(hook.target)||std::any_of(hooks.begin(),hooks.begin()+i,[&](const Hook& prior){
            return prior.target==hook.target;
        })){
            status="a native write entry is wrapped or aliased";
            return false;
        }
    }
    std::size_t created=0;
    for(const auto& hook:hooks){
        if(MH_CreateHook(hook.target,hook.replacement,hook.original)!=MH_OK)break;
        ++created;
    }
    if(created==hooks.size()){
        const bool queued=std::all_of(hooks.begin(),hooks.end(),[](const Hook& hook){return MH_QueueEnableHook(hook.target)==MH_OK;});
        if(queued&&MH_ApplyQueued()==MH_OK){
            Hooks::entries=hooks;
            native=std::move(immediate);
            multithread=std::move(nativeLock);
            Hooks::installed.store(this,std::memory_order_release);
            status="native writes guarded";
            return true;
        }
    }
    while(created)MH_RemoveHook(hooks[--created].target);
    status="a native write hook could not be installed";
    return false;
}

bool ReplayLightBuffers::Available(ID3D11DeviceContext* context)const noexcept{
    if(!native||context!=native.Get())return false;
    auto** table=*reinterpret_cast<void***>(context);
    return std::all_of(Hooks::entries.begin(),Hooks::entries.end(),[&](const Hook& hook){
        return table[hook.slot]==hook.target;
    });
}

void ReplayLightBuffers::Arm(ID3D11Buffer* list,ID3D11Buffer* grid,void* client,Freeze freeze) noexcept{
    auto lock=Acquire(native.Get());
    pending={list,grid,client,freeze};
    armed.store(freeze!=nullptr,std::memory_order_release);
}

void ReplayLightBuffers::Disarm() noexcept{
    auto lock=Acquire(native.Get());
    armed.store(false,std::memory_order_release);
    pending={};
}

void ReplayLightBuffers::BeforeWrite(ID3D11Resource* resource) noexcept{
    if(resource&&(resource==pending.list||resource==pending.grid))BeforeUnknownWrite();
}

void ReplayLightBuffers::BeforeWrite(ID3D11View* view) noexcept{
    if(!view)return;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    BeforeWrite(resource.Get());
}

void ReplayLightBuffers::BeforeBind(UINT count,ID3D11UnorderedAccessView* const* views) noexcept{
    if(!views||count==D3D11_KEEP_UNORDERED_ACCESS_VIEWS)return;
    for(UINT i=0;i<count&&Borrowed();++i)BeforeWrite(views[i]);
}

void ReplayLightBuffers::BeforeUnknownWrite() noexcept{
    const auto previous=pending;
    armed.store(false,std::memory_order_release);
    pending={};
    if(previous.freeze)previous.freeze(previous.client);
}
