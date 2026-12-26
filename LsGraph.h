#pragma once
#ifdef _WIN32
#include "ChihayaScaling.h"
#include <d3d11.h>
#include <d3d12.h>
#include <winrt/base.h>

namespace chihaya {
// 每次切换或重建重新核验。本地安装的内容不写入磁盘缓存或发布目录。
struct LsWeights {
    std::string_view image() const {
        return bytes;
    }
    std::string_view digest() const {
        return hash;
    }
    int build() const {
        return version;
    }

private:
    friend int readLsWeights(const Config&, fs::path, LsWeights&);
    std::string bytes, hash;
    int version = 0;
};
int readLsWeights(const Config& c, fs::path library, LsWeights& weights);
int selectLsGraph(const Config& c, const LsWeights& weights);
struct LsGraph;
std::shared_ptr<LsGraph> makeLsGraph(ID3D11Device* device, const Config& c, int w, int h, const LsWeights& weights);
std::shared_ptr<LsGraph> makeLsGraph12(ID3D12Device* device, const Config& c, int w, int h, const LsWeights& weights,
                                       ID3D12Resource* input0, ID3D12Resource* input1, ID3D12Resource* output);
void lsFrame12(LsGraph& graph, ID3D12GraphicsCommandList* cmd, int current, bool reset);
void lsPhase12(LsGraph& graph, ID3D12GraphicsCommandList* cmd, int phase);
void lsFrame(LsGraph& graph, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* source, bool reset);
void lsPhase(LsGraph& graph, ID3D11DeviceContext* ctx, int phase);
ID3D11ShaderResourceView* lsOutput(const LsGraph& graph);
Json lsStats(const LsGraph& graph);
}
#endif
