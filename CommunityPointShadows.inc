// The clustered-light mask channel identifies a shadow caster selected by the engine.
// Use that caster's existing shadow map at the glass surface, where the screen mask
// would describe the opaque surface behind the glass.
struct CommunityPointShadows {
    static constexpr UINT channels = 4;
    static constexpr UINT slices = 8;

    struct Projection {
        std::array<float, 16> transform;
        std::array<float, 4> parameters; // projection type, radius, bias, atlas slice
        std::array<float, 4> originAndFalloff;
    };
    static_assert(sizeof(Projection) == 96);

    ComPtr<ID3D11Buffer> projections;
    ComPtr<ID3D11ShaderResourceView> projectionsView, depthView;
    ID3D11DeviceContext* context{};
    uint64_t capturedFrame = ~0ull;

    static const RE::BSGraphics::DepthStencilData* DepthStencil() {
        const auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        if (!renderer) return nullptr;
        // Skyrim 1.6.1130+ added two RenderTargetData entries (+0x60) before depthStencils.
        const std::size_t offset = REL::Module::get().version() >= REL::Version{1, 6, 1130, 0} ? 0x2018u : 0x1FB8u;
        const auto* table = reinterpret_cast<const RE::BSGraphics::DepthStencilData*>(
            reinterpret_cast<const std::byte*>(renderer) + offset);
        return &table[RE::RENDER_TARGET_DEPTHSTENCIL::kSHADOWMAPS];
    }

    static const std::byte* Descriptor(const RE::BSShadowLight& light) {
        // The older SDK names the native array unk148. Its elements are shadow-map
        // descriptors. Only the first element's projection, target and slice are used.
        static_assert(offsetof(RE::BSShadowLight, unk148) == 0x148);
        return light.unk148.empty() ? nullptr : reinterpret_cast<const std::byte*>(light.unk148.data());
    }

    bool initialize(ID3D11DeviceContext* c) {
        if (projectionsView) return true;
        ComPtr<ID3D11Device> device;
        c->GetDevice(&device);
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = sizeof(Projection) * channels;
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        buffer.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        buffer.StructureByteStride = sizeof(Projection);
        if (FAILED(device->CreateBuffer(&buffer, nullptr, projections.ReleaseAndGetAddressOf()))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        view.Buffer.NumElements = channels;
        return SUCCEEDED(device->CreateShaderResourceView(projections.Get(), &view, &projectionsView));
    }

    void capture(ID3D11DeviceContext* c, uint64_t frameNumber) {
        if (context == c && capturedFrame == frameNumber) return;
        if (context != c) {
            projections.Reset();
            projectionsView.Reset();
            context = c;
        }
        capturedFrame = frameNumber;
        depthView.Reset();
        const auto* scene = RE::BSShaderManager::State::GetSingleton().shadowSceneNode[0];
        if (!scene) return;
        const auto& sceneData = scene->GetRuntimeData();
        const auto* stencil = DepthStencil();
        if (!stencil || !stencil->texture || !stencil->depthSRV) return;
        auto* depth = reinterpret_cast<ID3D11ShaderResourceView*>(stencil->depthSRV);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        depth->GetDesc(&view);
        if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2DARRAY ||
            (view.Format != DXGI_FORMAT_R16_UNORM && view.Format != DXGI_FORMAT_R32_FLOAT) ||
            view.Texture2DArray.MostDetailedMip != 0 || view.Texture2DArray.FirstArraySlice != 0) return;

        static const auto parabolic = REL::Relocation<std::uintptr_t>{ RE::VTABLE_BSShadowParabolicLight[0] }.address();
        static const auto frustum = REL::Relocation<std::uintptr_t>{ RE::VTABLE_BSShadowFrustumLight[0] }.address();
        std::array<Projection, channels> data{};
        std::array<unsigned, channels> channelClaims{};
        std::array<unsigned, slices> sliceClaims{};
        {
            RE::BSSpinLockGuard lock(sceneData.unk1A8);
            const auto& selected = sceneData.shadowCasterLights;
            if (selected.empty()) return;
            // The owning array is live; the accumulator can retain stale pointers. Check
            // membership in the accumulator without dereferencing any of its pointers.
            for (const auto& entry : sceneData.unk148) {
                const auto* light = entry.get();
                if (!light || !light->light || std::find(selected.begin(), selected.end(), light) == selected.end()) continue;
                const auto kind = *reinterpret_cast<const std::uintptr_t*>(light);
                if (kind != parabolic && kind != frustum) continue;
                const auto& shadow = *static_cast<const RE::BSShadowLight*>(light);
                // maskIndex and shadowMapCount in the native layout.
                const UINT channel = shadow.unk520;
                const UINT mapCount = shadow.unk140;
                if (channel >= channels || (mapCount != 1 && mapCount != 2)) continue;
                const auto* descriptor = Descriptor(shadow);
                if (!descriptor) continue;
                uint32_t target{}, slice{};
                std::memcpy(&target, descriptor + 0x54, sizeof(target));
                std::memcpy(&slice, descriptor + 0x58, sizeof(slice));
                if (target != RE::RENDER_TARGET_DEPTHSTENCIL::kSHADOWMAPS ||
                    slice >= slices || slice >= view.Texture2DArray.ArraySize) continue;
                ++channelClaims[channel];
                ++sliceClaims[slice];

                const auto& position = light->light->world.translate;
                const auto radius = light->light->GetLightRuntimeData().radius.x;
                const auto bias = shadow.shadowBiasScale;
                if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(bias) || bias < 0 ||
                    !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) continue;
                float falloff = 2.f;
                if (kind == frustum) {
                    // BSShadowFrustumLight::falloff on the SE/AE layout.
                    std::memcpy(&falloff, reinterpret_cast<const std::byte*>(&shadow) + 0x568, sizeof(falloff));
                    if (!std::isfinite(falloff) || falloff <= 0) falloff = 2.f;
                }

                Projection projection{};
                std::memcpy(projection.transform.data(), descriptor, sizeof(projection.transform));
                // Rebase the same world-to-light matrix around the light for distant cells.
                for (unsigned column = 0; column < 4; ++column) {
                    projection.transform[12 + column] = float(
                        double(position.x) * projection.transform[column] +
                        double(position.y) * projection.transform[4 + column] +
                        double(position.z) * projection.transform[8 + column] + projection.transform[12 + column]);
                }
                if (!std::all_of(projection.transform.begin(), projection.transform.end(), [](float v) { return std::isfinite(v); })) continue;
                projection.parameters = { kind == parabolic ? float(mapCount) : 0.f, radius, .00025f * bias, float(slice) };
                projection.originAndFalloff = { position.x, position.y, position.z, falloff };
                data[channel] = projection;
            }
        }
        bool any = false;
        for (unsigned channel = 0; channel < channels; ++channel) {
            auto& projection = data[channel];
            if (projection.parameters[1] <= 0) continue;
            if (channelClaims[channel] != 1 || sliceClaims[unsigned(projection.parameters[3])] != 1) projection = {};
            else any = true;
        }
        if (!any || !initialize(c)) return;
        c->UpdateSubresource(projections.Get(), 0, nullptr, data.data(), 0, 0);
        depthView = depth;
        static bool reported = false;
        if (!reported) {
            reported = true;
            SKSE::log::info("[DBL-CS-lighting] Sampling the engine's current local shadow maps");
        }
    }
};
