#pragma once

#include <Windows.h>
#include <Psapi.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace dbl::native_d3d11 {
inline bool IsWineOrProton() noexcept {
    static const bool wine=[] {
        const auto ntdll=GetModuleHandleW(L"ntdll.dll");
        return ntdll&&GetProcAddress(ntdll,"wine_get_version")!=nullptr;
    }();
    return wine;
}

inline MODULEINFO SystemD3D11Module() noexcept {
    static const MODULEINFO runtime=[] {
        wchar_t directory[MAX_PATH]{};
        const UINT length=GetSystemDirectoryW(directory,MAX_PATH);
        MODULEINFO info{};
        if(length&&length<MAX_PATH){
            const auto path=std::wstring(directory,length)+L"\\d3d11.dll";
            if(const auto module=GetModuleHandleW(path.c_str()))
                K32GetModuleInformation(GetCurrentProcess(),module,&info,sizeof(info));
        }
        return info;
    }();
    return runtime;
}

inline bool OwnsAddress(const void* address){
    if(IsWineOrProton())return false;
    const auto runtime=SystemD3D11Module();
    const auto start=reinterpret_cast<std::uintptr_t>(runtime.lpBaseOfDll);
    const auto value=reinterpret_cast<std::uintptr_t>(address);
    return start&&value>=start&&value-start<runtime.SizeOfImage;
}

inline bool OwnsMethod(const void* object,std::size_t slot){
    return object&&OwnsAddress((*static_cast<const void* const* const*>(object))[slot]);
}

inline bool OwnsObject(const void* object){
    // The native immediate context can have a copied vtable outside the image.
    // Verify the COM implementation slots rather than the table allocation.
    return OwnsMethod(object,0)&&OwnsMethod(object,1)&&OwnsMethod(object,2);
}

inline bool IsWrappedImmediateContext(const void* object){
    // Third-party Windows D3D11 wrappers (such as ENB's d3d11.dll) load system
    // d3d11.dll while wrapping the immediate context with their own COM object.
    // Keep Wine/Proton and standalone Vulkan replacements on the native path.
    if(!object||IsWineOrProton())return false;
    const auto runtime=SystemD3D11Module();
    return runtime.lpBaseOfDll!=nullptr&&!OwnsObject(object);
}

inline bool AllowExtendedContext(const void* object){
    // On wrapped immediate contexts (e.g. ENB's d3d11.dll), QueryInterface for
    // ID3D11DeviceContext1 can return the unwrapped system context or a separate
    // interface that bypasses/desyncs the wrapper's constant-buffer state cache.
    // Stay strictly on ID3D11DeviceContext so every CB bind/restore stays in sync.
    return object!=nullptr&&!IsWrappedImmediateContext(object);
}

template <typename ExtendedContext, typename Context>
inline void QueryExtendedContext(Context* ctx, ExtendedContext** out) noexcept {
    if (!out) return;
    *out = nullptr;
    if (AllowExtendedContext(ctx)) {
        ctx->QueryInterface(__uuidof(ExtendedContext), reinterpret_cast<void**>(out));
    }
}

inline std::string DescribeContextOwner(const void* object){
    if(!object)return "null";
    if(IsWineOrProton())return "wine/proton";
    const void* slot=(*static_cast<const void* const* const*>(object))[0];
    HMODULE owner{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(slot),&owner)||!owner){
        return OwnsObject(object)?"system d3d11.dll":"unknown";
    }
    wchar_t path[MAX_PATH]{};
    const DWORD len=GetModuleFileNameW(owner,path,MAX_PATH);
    if(!len||len>=MAX_PATH)return OwnsObject(object)?"system d3d11.dll":"wrapped";
    std::wstring wide(path,len);
    if(const auto slash=wide.find_last_of(L"\\/");slash!=std::wstring::npos)wide=wide.substr(slash+1);
    std::string utf8;
    const int needed=WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),nullptr,0,nullptr,nullptr);
    if(needed>0){
        utf8.resize(size_t(needed));
        WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),utf8.data(),needed,nullptr,nullptr);
    }
    if(OwnsObject(object))return "system " + (utf8.empty()?std::string("d3d11.dll"):utf8);
    return "wrapped(" + (utf8.empty()?std::string("unknown"):utf8) + ")";
}
}
