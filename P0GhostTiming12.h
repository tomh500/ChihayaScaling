Json p0GhostGpuTime(Render12 &renderer, ID3D12Resource *readback, const char *scope) {
    UINT64 frequency = 0;
    check(renderer.data->queue->GetTimestampFrequency(&frequency));
    void *mapped = nullptr;
    check(readback->Map(0, nullptr, &mapped));
    UINT64 ticks[2]{};
    std::memcpy(ticks, mapped, sizeof(ticks));
    D3D12_RANGE written{0, 0};
    readback->Unmap(0, &written);
    bool valid = frequency > 0 && ticks[1] > ticks[0];
    Json milliseconds = nullptr;
    if (valid) {
        milliseconds = 1000. * double(ticks[1] - ticks[0]) / double(frequency);
    }
    return Json{{"scope", scope}, {"timestamp_ticks", {ticks[0], ticks[1]}},
                {"frequency_hz", frequency}, {"gpu_ms", milliseconds}, {"valid", valid},
                {"samples", 1}, {"performance_gate_verdict", "insufficient single diagnostic sample"},
                {"cpu_creation_and_readback_included", false}, {"model_dispatch_included", false}};
}

void p0GhostDrawProtection(Render12 &renderer, Network &net, int phase, bool measure) {
    auto &a = *renderer.data;
    com_ptr<ID3D12QueryHeap> queries;
    D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
    Resource readback;
    if (measure) {
        check(a.d->CreateQueryHeap(&desc, IID_PPV_ARGS(queries.put())));
        readback = a.buffer(16, D3D12_HEAP_TYPE_READBACK, dest);
    }
    renderer.finish();
    a.begin();
    auto cmd = a.cmd.get();
    a.transition(a.arena, uav, pixels);
    a.transition(a.history, uav, pixels);
    a.transition(a.middle.res, common, target);
    a.viewport(a.middle, 0, 0, float(a.w), float(a.h));
    cmd->SetGraphicsRootSignature(a.graph.get());
    cmd->SetPipelineState(a.generate.get());
    float time[] = {float(phase) / 4, float(net.previousPair), float(net.linear), 0};
    cmd->SetGraphicsRoot32BitConstants(0, 20, &net.render, 0);
    cmd->SetGraphicsRoot32BitConstants(1, 4, time, 0);
    cmd->SetGraphicsRootDescriptorTable(2, a.srv(a.frame(1 - a.current)));
    cmd->SetGraphicsRootDescriptorTable(3, a.srv(a.frame(a.current)));
    cmd->SetGraphicsRootDescriptorTable(4, a.srv(a.mask));
    cmd->SetGraphicsRootDescriptorTable(6, a.view(23));
    cmd->SetGraphicsRootDescriptorTable(7, a.view(24));
    if (measure) {
        cmd->EndQuery(queries.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
    }
    cmd->DrawInstanced(3, 1, 0, 0);
    if (measure) {
        cmd->EndQuery(queries.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
    }
    a.transition(a.middle.res, target, common);
    a.transition(a.history, pixels, uav);
    a.transition(a.arena, pixels, uav);
    if (measure) {
        cmd->ResolveQueryData(queries.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, readback.get(), 0);
    }
    a.submit();
    a.used[0] = a.used[1] = a.serial;
    a.wait(a.serial);
    if (!measure) {
        return;
    }
    wchar_t output[32768]{};
    GetEnvironmentVariableW(L"CHIHAYA_P0_GHOST_DIR", output, 32768);
    std::ofstream report(fs::path(output) / "protection-timing.json");
    report << p0GhostGpuTime(renderer, readback.get(), "candidate protection pixel shader total; not delta versus default").dump(2);
    if (!report) {
        throw std::runtime_error("Cannot save P0 protection GPU timestamp");
    }
}

void p0GhostMeasureProtection(Render12 &renderer, Network &net, int phase) {
    p0GhostDrawProtection(renderer, net, phase, true);
}

void p0GhostDrawBranches(Render12 &renderer, Network &net, int phase, const wchar_t *path) {
    renderer.finish();
    auto original = std::move(renderer.data->generate);
    p0GhostInstallProtectionMode(renderer, path, true);
    p0GhostDrawProtection(renderer, net, phase, false);
    renderer.data->generate = std::move(original);
}
