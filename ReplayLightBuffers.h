#pragma once

#include <d3d11_4.h>
#include <wrl/client.h>

// A read window for private D3D11 structured buffers. A writer first enqueues
// copies of the old contents on the same immediate context. The client owns
// the source references, destinations and shader views through replay.
class ReplayLightBuffers {
public:
    using Freeze = void(*)(void*) noexcept;
    struct Lock {
        explicit Lock(ID3D11Multithread* multithread) noexcept : owner(multithread){
            if(owner)owner->Enter();
        }
        ~Lock(){if(owner)owner->Leave();}
        Lock(const Lock&)=delete;
        Lock& operator=(const Lock&)=delete;
    private:
        ID3D11Multithread* owner;
    };

    bool Install(ID3D11DeviceContext*,ID3D11DeviceContext1*) noexcept;
    bool Available(ID3D11DeviceContext*)const noexcept;
    const char* Status()const noexcept{return status;}
    Lock Acquire(ID3D11DeviceContext* context)const noexcept{
        return Lock(context==native.Get()?multithread.Get():nullptr);
    }
    void Arm(ID3D11Buffer* list,ID3D11Buffer* grid,void* client,Freeze freeze) noexcept;
    void Disarm() noexcept;
    bool Borrowed()const noexcept{return pending.freeze!=nullptr;}

private:
    struct Pending {
        ID3D11Resource* list{};
        ID3D11Resource* grid{};
        void* client{};
        Freeze freeze{};
    } pending;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> native;
    Microsoft::WRL::ComPtr<ID3D11Multithread> multithread;
    const char* status="not installed";
    bool attempted=false;

    void BeforeWrite(ID3D11Resource*) noexcept;
    void BeforeWrite(ID3D11View*) noexcept;
    void BeforeBind(UINT,ID3D11UnorderedAccessView* const*) noexcept;
    void BeforeUnknownWrite() noexcept;

    struct Hooks;
};
