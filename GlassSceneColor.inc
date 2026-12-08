// This is independent of the CS point-light ABI. Read the verified scene
// contract for MAIN and for inventory models blending without refraction.
struct GlassSceneColor {
    static inline ShaderCompatibility::SceneColor layout{};
    static constexpr UINT bindingSlot=9;
    static constexpr UINT registersPerBinding=16;
    static constexpr unsigned inventoryOutputFlag=1024;
    static constexpr unsigned authoredEnvironmentFlag=4096;
    static constexpr unsigned linearWearTextureFlag=8192;

    static bool HardwareDecodesSRGB(DXGI_FORMAT format){
        switch(format){
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_UNORM_SRGB:
        case DXGI_FORMAT_BC7_UNORM_SRGB:
            return true;
        default:
            return false;
        }
    }

    // D3D11.1 offsets and counts are aligned to 16 registers. Rebind a
    // read-only view of the relevant window, with no CPU read of shader data.
    static bool Read(ID3D11DeviceContext* context,ID3D11DeviceContext1* ranged,NativeConstantSlice& slice){
        if(!layout.flag||!ranged)return false;
        slice.Read(context,ranged,false,layout.slot);
        const UINT base=layout.firstRegister;
        const bool valid=slice.Contains(base+layout.requiredRegisters)&&
            base<=D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT-registersPerBinding&&
            !(slice.first&(registersPerBinding-1))&&
            slice.first<=D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT-base-registersPerBinding;
        if(!valid)return false;
        slice.first+=base;
        slice.count=registersPerBinding;
        return true;
    }

    struct Binding {
        ID3D11DeviceContext* context;
        ID3D11DeviceContext1* ranged;
        NativeConstantSlice saved;
        bool bound;
        Binding(ID3D11DeviceContext* c,ID3D11DeviceContext1* r,const NativeConstantSlice* slice):
            context(c),ranged(r),bound(r&&slice){
            if(bound){
                saved.Read(context,ranged,false,bindingSlot);
                slice->Bind(context,ranged,false,bindingSlot);
            }
        }
        ~Binding(){if(bound)saved.Bind(context,ranged,false,bindingSlot);}
    };
};
