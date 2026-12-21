struct BottledDepthCache {
    ComPtr<ID3D11DepthStencilView> previous;
    BottledDepthSource converted=BottledDepthSource::None;
    void reset(){ previous.Reset(); converted=BottledDepthSource::None; }
} bottledDepthCache;

// Scope glass compatibility to the actual world color and floating-point
// depth/stencil views. The engine's main-depth slot may name a different view.
bool UsesBottledWorldGlassDepth(ID3D11DeviceContext* ctx){
    if(ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    ComPtr<ID3D11RenderTargetView> color;
    ComPtr<ID3D11DepthStencilView> depthView;
    ctx->OMGetRenderTargets(1,&color,&depthView);
    if(!depthView||!IsMainSceneTarget(color.Get()))return false;

    if(bottledDepthCache.previous!=depthView){
        bottledDepthCache.previous=depthView;
        bottledDepthCache.converted=IdentifyBottledDepth(*depthView.Get());
        if(bottledDepthCache.converted!=BottledDepthSource::None){
            static bool reportedResource=false,reportedView=false;
            const bool resource=bottledDepthCache.converted==BottledDepthSource::NamedResource;
            bool& reported=resource?reportedResource:reportedView;
            if(!reported){
                reported=true;
                SKSE::log::info("[DBL-glass-depth] MAIN reverse-Z detection={}",resource?"named-resource":"named-view");
            }
        }
    }
    return bottledDepthCache.converted!=BottledDepthSource::None;
}

bool IsNativeGlassColorPass(ID3D11DeviceContext* ctx){
    ComPtr<ID3D11BlendState> blendState;
    ctx->OMGetBlendState(&blendState,nullptr,nullptr);
    if(!blendState)return false;
    D3D11_BLEND_DESC desc{};
    blendState->GetDesc(&desc);
    const auto& color=desc.RenderTarget[0];
    return color.BlendEnable&&(color.RenderTargetWriteMask&7)&&
        (color.DestBlend==D3D11_BLEND_INV_SRC_ALPHA||color.DestBlend==D3D11_BLEND_ONE||
         color.DestBlend==D3D11_BLEND_INV_BLEND_FACTOR);
}
