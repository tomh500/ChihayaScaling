// 仅由独立 P0 wrapper 包含。命令和资源在返回前完成，不改变正常 Render12。
void p0GhostPreparePatch(Render12 &renderer, const wchar_t *path) {
    auto &a = *renderer.data;
    renderer.finish();
    wchar_t timingOption[2]{};
    bool timingEnabled = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_TIMING", timingOption, 2) == 1 && timingOption[0] == L'1';
    wchar_t traceOption[2]{};
    bool traceEnabled = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_PATCH_TRACE", traceOption, 2) == 1 && traceOption[0] == L'1';
    if (traceEnabled && timingEnabled) {
        throw std::runtime_error("P0 intermediate copies cannot be included in the matcher timestamp");
    }
    com_ptr<ID3D12QueryHeap> queries;
    Resource timingReadback;
    if (timingEnabled) {
        D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
        check(a.d->CreateQueryHeap(&desc, IID_PPV_ARGS(queries.put())));
        timingReadback = a.buffer(16, D3D12_HEAP_TYPE_READBACK, dest);
    }
    int qw = (a.w + 3) / 4;
    int qh = (a.h + 3) / 4;
    D3D12_DESCRIPTOR_RANGE ranges[] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 0}
    };
    D3D12_ROOT_PARAMETER roots[3]{};
    roots[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    roots[0].Constants = {0, 0, 8};
    for (int i = 0; i < 2; ++i) {
        roots[i + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        roots[i + 1].DescriptorTable = {1, &ranges[i]};
    }
    D3D12_ROOT_SIGNATURE_DESC desc{3, roots};
    com_ptr<ID3DBlob> signature, errors;
    check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, signature.put(), errors.put()));
    com_ptr<ID3D12RootSignature> root;
    check(a.d->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(root.put())));
    Pipeline kernels[3];
    const char *names[] = {"p0Match", "p0Spread", "p0Pack"};
    fs::path shader = fs::path(path).parent_path() / "P0GhostPatch.hlsl";
    wchar_t photometric[2]{};
    bool relativeCenter = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_PHOTOMETRIC", photometric, 2) == 1 && photometric[0] == L'1';
    wchar_t reverseOption[2]{};
    bool reverseRefine = GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_REVERSE", reverseOption, 2) == 1 && reverseOption[0] == L'1';
    wchar_t basinOption[2]{};
    int basins = 1;
    if (GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_BASINS", basinOption, 2) == 1 && basinOption[0] == L'4') {
        basins = 4;
    }
    std::vector<D3D_SHADER_MACRO> macros;
    if (relativeCenter) {
        macros.push_back({"P0_PATCH_RELATIVE_CENTER", "1"});
    }
    if (reverseRefine) {
        macros.push_back({"P0_PATCH_REVERSE_REFINE", "1"});
    }
    if (basins == 4) {
        macros.push_back({"P0_PATCH_BASINS", "4"});
    }
    macros.push_back({nullptr, nullptr});
    const D3D_SHADER_MACRO *options = nullptr;
    if (relativeCenter || reverseRefine || basins == 4) {
        options = macros.data();
    }
    for (int i = 0; i < 3; ++i) {
        com_ptr<ID3DBlob> blob;
        errors = nullptr;
        auto hr = D3DCompileFromFile(shader.c_str(), options, nullptr, names[i], "cs_5_0",
                                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.put(), errors.put());
        if (errors && FAILED(hr)) {
            fprintf(stderr, "%s\n", static_cast<const char *>(errors->GetBufferPointer()));
        }
        check(hr);
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
        pipeline.pRootSignature = root.get();
        pipeline.CS = {blob->GetBufferPointer(), blob->GetBufferSize()};
        check(a.d->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(kernels[i].put())));
    }
    Resource images[3];
    for (int i = 0; i < 3; ++i) {
        auto format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        int width = qw;
        int height = qh;
        if (i == 2) {
            format = DXGI_FORMAT_R32_FLOAT;
            width = a.w;
            height = a.h;
        }
        D3D12_RESOURCE_DESC texture{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, UINT64(width), UINT(height), 1, 1,
                                   format, {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        check(a.d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture, uav, nullptr,
                                           IID_PPV_ARGS(images[i].put())));
    }
    constexpr int stages = 7;
    Resource traceReadbacks[6];
    UINT tracePitch = (UINT(qw * 4 * sizeof(float)) + 255) & ~255u;
    if (traceEnabled) {
        for (int stage = 0; stage < 6; ++stage) {
            traceReadbacks[stage] = a.buffer(UINT64(tracePitch) * qh, D3D12_HEAP_TYPE_READBACK, dest);
        }
    }
    com_ptr<ID3D12DescriptorHeap> heap;
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, stages * 5,
                                      D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    check(a.d->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(heap.put())));
    UINT stride = a.d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu = [&](int index) {
        return D3D12_CPU_DESCRIPTOR_HANDLE{heap->GetCPUDescriptorHandleForHeapStart().ptr + size_t(index) * stride};
    };
    auto gpu = [&](int index) {
        return D3D12_GPU_DESCRIPTOR_HANDLE{heap->GetGPUDescriptorHandleForHeapStart().ptr + UINT64(index) * stride};
    };
    // 每一阶段使用独立描述符，避免CPU改写尚在队列中的描述符。
    for (int stage = 0; stage < stages; ++stage) {
        a.d->CreateShaderResourceView(a.frame(1 - a.current).res.get(), nullptr, cpu(stage * 5));
        a.d->CreateShaderResourceView(a.frame(a.current).res.get(), nullptr, cpu(stage * 5 + 1));
        int previous = 1;
        int next = 0;
        if (stage > 0) {
            previous = (stage - 1) % 2;
            next = stage % 2;
        }
        a.d->CreateShaderResourceView(images[previous].get(), nullptr, cpu(stage * 5 + 2));
        a.d->CreateUnorderedAccessView(images[next].get(), nullptr, nullptr, cpu(stage * 5 + 3));
        a.d->CreateUnorderedAccessView(images[2].get(), nullptr, nullptr, cpu(stage * 5 + 4));
    }
    a.begin();
    auto shaderHeap = heap.get();
    a.cmd->SetDescriptorHeaps(1, &shaderHeap);
    a.cmd->SetComputeRootSignature(root.get());
    auto readState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    // 此P0入口使用COMMON共享输入。原隐式提升合法，此处显式包住计算读取便于核验。
    a.transition(a.frame(1 - a.current).res, common, readState);
    a.transition(a.frame(a.current).res, common, readState);
    for (int stage = 0; stage < stages; ++stage) {
        int values[] = {a.w, a.h, qw, qh, 1, 0, 0, 0};
        int kernel = 0;
        if (stage > 0 && stage < 6) {
            kernel = 1;
            values[4] = 1 << (stage - 1);
            if (stage >= 2) {
                a.transition(images[stage % 2], readState, uav);
            }
        } else if (stage == 6) {
            kernel = 2;
        }
        a.cmd->SetPipelineState(kernels[kernel].get());
        a.cmd->SetComputeRoot32BitConstants(0, 8, values, 0);
        a.cmd->SetComputeRootDescriptorTable(1, gpu(stage * 5));
        a.cmd->SetComputeRootDescriptorTable(2, gpu(stage * 5 + 3));
        if (timingEnabled && stage == 0) {
            a.cmd->EndQuery(queries.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        }
        int width = qw;
        int height = qh;
        if (stage == 6) {
            width = a.w;
            height = a.h;
        }
        a.cmd->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
        if (stage < 6) {
            a.barrier(images[stage % 2]);
            a.transition(images[stage % 2], uav, readState);
            if (traceEnabled) {
                a.transition(images[stage % 2], readState, D3D12_RESOURCE_STATE_COPY_SOURCE);
                D3D12_TEXTURE_COPY_LOCATION from{images[stage % 2].get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
                D3D12_TEXTURE_COPY_LOCATION to{traceReadbacks[stage].get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
                to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, UINT(qw), UINT(qh), 1, tracePitch};
                a.cmd->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                a.transition(images[stage % 2], D3D12_RESOURCE_STATE_COPY_SOURCE, readState);
            }
        }
    }
    if (timingEnabled) {
        a.cmd->EndQuery(queries.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        a.cmd->ResolveQueryData(queries.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, timingReadback.get(), 0);
    }
    a.transition(a.frame(1 - a.current).res, readState, common);
    a.transition(a.frame(a.current).res, readState, common);
    a.barrier(images[2]);
    a.transition(images[2], uav, D3D12_RESOURCE_STATE_COPY_SOURCE);
    UINT pitch = (UINT(a.w * sizeof(float)) + 255) & ~255u;
    auto readback = a.buffer(UINT64(pitch) * a.h, D3D12_HEAP_TYPE_READBACK, dest);
    D3D12_TEXTURE_COPY_LOCATION from{images[2].get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION to{readback.get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32_FLOAT, UINT(a.w), UINT(a.h), 1, pitch};
    a.cmd->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    a.transition(images[2], D3D12_RESOURCE_STATE_COPY_SOURCE, pixels);
    a.submit();
    a.wait(a.serial);
    if (traceEnabled) {
        wchar_t output[32768]{};
        GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_DIR", output, 32768);
        Json rows = Json::array();
        for (int stage = 0; stage < 6; ++stage) {
            void *mapped = nullptr;
            check(traceReadbacks[stage]->Map(0, nullptr, &mapped));
            std::vector<float> values(size_t(qw) * qh * 4);
            for (int y = 0; y < qh; ++y) {
                std::memcpy(values.data() + size_t(y) * qw * 4,
                            static_cast<const BYTE *>(mapped) + size_t(y) * tracePitch, qw * 4 * sizeof(float));
            }
            D3D12_RANGE written{0, 0};
            traceReadbacks[stage]->Unmap(0, &written);
            std::string name = "patch-stage" + std::to_string(stage) + ".rgba32";
            std::ofstream file(fs::path(output) / name, std::ios::binary);
            file.write(reinterpret_cast<const char *>(values.data()), std::streamsize(values.size() * sizeof(float)));
            if (!file) {
                throw std::runtime_error("Cannot save P0 intermediate patch map");
            }
            int valid = 0;
            for (size_t i = 3; i < values.size(); i += 4) {
                if (values[i] > 0) {
                    ++valid;
                }
            }
            int radius = 0;
            if (stage > 0) {
                radius = 1 << (stage - 1);
            }
            rows.push_back(Json{{"stage", stage}, {"file", name}, {"radius_grid_cells", radius}, {"valid_cells", valid}});
        }
        std::ofstream report(fs::path(output) / "patch-stages.json");
        report << Json{{"qw", qw}, {"qh", qh}, {"channels", {"dx", "dy", "seed_error", "seed_margin"}},
                       {"stage0", "native proposals before propagation"}, {"stages", rows},
                       {"origin_rule", "recover predecessor from previous stage, source RGB path gate and lowest propagation error"},
                       {"gpu_timing_includes_diagnostic_copies", false}}.dump(2);
        if (!report) {
            throw std::runtime_error("Cannot save P0 intermediate patch metadata");
        }
    }
    if (timingEnabled) {
        wchar_t output[32768]{};
        GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_DIR", output, 32768);
        std::ofstream report(fs::path(output) / "patch-timing.json");
        report << p0GhostGpuTime(renderer, timingReadback.get(), "matcher, confidence spread and conservative upsample GPU dispatches").dump(2);
        if (!report) {
            throw std::runtime_error("Cannot save P0 matcher GPU timestamp");
        }
    }
    void *mapped = nullptr;
    check(readback->Map(0, nullptr, &mapped));
    std::vector<float> codes(size_t(a.w) * a.h);
    for (int y = 0; y < a.h; ++y) {
        std::memcpy(codes.data() + size_t(y) * a.w, static_cast<const BYTE *>(mapped) + size_t(y) * pitch, a.w * sizeof(float));
    }
    D3D12_RANGE written{0, 0};
    readback->Unmap(0, &written);
    wchar_t output[32768]{};
    GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_DIR", output, 32768);
    std::ofstream raw(fs::path(output) / "patch-motion.f32", std::ios::binary);
    raw.write(reinterpret_cast<const char *>(codes.data()), std::streamsize(codes.size() * sizeof(float)));
    Json histogram = Json::object();
    int valid = 0;
    for (float code : codes) {
        if (code < 4096) {
            continue;
        }
        int bits = int(code) - 4096;
        int dx = (bits & 31) - 8;
        int dy = (bits >> 5) - 8;
        auto key = std::to_string(dx) + "," + std::to_string(dy);
        int count = histogram.value(key, 0);
        histogram[key] = count + 1;
        ++valid;
    }
    std::ofstream report(fs::path(output) / "patch-motion.json");
    report << Json{{"w", a.w}, {"h", a.h}, {"source_grid_step", 4}, {"source_grid_offset", 1},
                   {"valid_pixels", valid}, {"histogram_dx_dy", histogram}, {"gpu_computed", true},
                   {"photometric_relative_center", relativeCenter},
                   {"reverse_refine", reverseRefine},
                   {"coarse_basins", basins}, {"intermediate_stage_readback", traceEnabled},
                   {"input_explicit_common_compute_common", true},
                   {"performance_measured", false}}.dump(2);
    if (!raw || !report) {
        throw std::runtime_error("Cannot save P0 GPU patch motion evidence");
    }
    a.mask = Texture{std::move(images[2]), a.w, a.h, 7};
    a.d->CreateShaderResourceView(a.mask.res.get(), nullptr,
                                 {a.views->GetCPUDescriptorHandleForHeapStart().ptr + size_t(a.stride) * 7});
}
