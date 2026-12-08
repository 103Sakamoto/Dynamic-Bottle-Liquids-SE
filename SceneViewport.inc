bool ViewportFitsTexture(const D3D11_VIEWPORT& viewport,UINT width,UINT height){
    return viewport.TopLeftX>=0&&viewport.TopLeftY>=0&&viewport.Width>=1&&viewport.Height>=1&&
        viewport.TopLeftX+viewport.Width<=width&&viewport.TopLeftY+viewport.Height<=height&&
        viewport.MinDepth>=0&&viewport.MaxDepth<=1&&viewport.MaxDepth>viewport.MinDepth;
}

V4 ViewportArea(const D3D11_VIEWPORT& viewport){
    return {viewport.TopLeftX,viewport.TopLeftY,viewport.Width,viewport.Height};
}

struct SceneViewportBuffer {
    using Bounds=std::array<std::int32_t,4>;
    ComPtr<ID3D11Buffer> buffer;
    Bounds bounds{};

    static Bounds texels(V4 area){
        // Use the first and last pixel centers rasterized inside the viewport.
        return {int(std::ceil(area.x-.5f)),int(std::ceil(area.y-.5f)),
                int(std::ceil(area.x+area.z-.5f))-1,int(std::ceil(area.y+area.w-.5f))-1};
    }

    void update(ID3D11DeviceContext* context,Bounds next){
        if(!buffer){
            ComPtr<ID3D11Device> device;
            context->GetDevice(&device);
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth=sizeof(Bounds);
            desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA data{next.data(),0,0};
            check(device->CreateBuffer(&desc,&data,&buffer));
        }else if(next!=bounds)context->UpdateSubresource(buffer.Get(),0,nullptr,next.data(),0,0);
        bounds=next;
    }
};

struct SceneViewportBinding {
    static constexpr UINT slot=13;
    ID3D11DeviceContext* context;
    ComPtr<ID3D11DeviceContext1> extended;
    NativeConstantSlice previous;
    bool compute;

    SceneViewportBinding(ID3D11DeviceContext* context,ID3D11Buffer* buffer,bool compute)
        :context(context),compute(compute){
        context->QueryInterface(IID_PPV_ARGS(&extended));
        if(compute){
            if(extended)extended->CSGetConstantBuffers1(slot,1,&previous.buffer,&previous.first,&previous.count);
            else context->CSGetConstantBuffers(slot,1,&previous.buffer);
            context->CSSetConstantBuffers(slot,1,&buffer);
        }else{
            previous.Read(context,extended.Get(),false,slot);
            context->PSSetConstantBuffers(slot,1,&buffer);
        }
    }
    ~SceneViewportBinding(){
        if(!compute){
            previous.Bind(context,extended.Get(),false,slot);
            return;
        }
        auto* buffer=previous.buffer.Get();
        if(extended)extended->CSSetConstantBuffers1(slot,1,&buffer,&previous.first,&previous.count);
        else context->CSSetConstantBuffers(slot,1,&buffer);
    }
};
