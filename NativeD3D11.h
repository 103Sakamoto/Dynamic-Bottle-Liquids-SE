#pragma once

#include <Windows.h>
#include <Psapi.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace dbl::native_d3d11 {
inline bool OwnsAddress(const void* address){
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
}
