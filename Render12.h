#pragma once
#include <d3d11.h>
#include <dxgi1_4.h>
#include <winrt/base.h>

namespace chihaya {
struct Network;
struct LsGraph;
struct LsWeights;
struct Overlay;
struct PhasePlan;
struct Render12 {
    struct Data;
    std::unique_ptr<Data> data;
    Render12(IDXGIFactory2*, IDXGIAdapter*, ID3D11Device*, HWND, DXGI_SWAP_CHAIN_DESC1&, int, int, const Config&);
    ~Render12();
    winrt::com_ptr<IDXGISwapChain1> chain;
    void model(Network&);
    void prepareModel(Network&);
    void commitModel();
    void discardModel();
    void prepareMode(const Config&);
    void switchMode();
    void input(ID3D11Texture2D*);
    std::shared_ptr<LsGraph> prepareLs(const Config&, const LsWeights&);
    void lsInput(const std::shared_ptr<LsGraph>&, bool reset);
    void lsGenerate(int phase);
    bool prepareLsBridge(ID3D11Device*);
    ID3D11RenderTargetView* lsBridgeTarget();
    void temporal(double dt);
    ID3D11Texture2D* captureTarget();
    bool cut(Network&, double);
    void reset();
    void finish();
    void generate(Network&, int, int, double&, double&, double* extra = nullptr, bool sample = true);
    unsigned frayxel(double pts,bool reset,double& pair,double& mid,double target);
    const PhasePlan& frayxelPlan() const;
    void selectPhase(int phase);
    uint64_t frayxelBytes() const;
    const char* frayxelInput() const;
    void output(bool generated, Overlay&, HWND, bool);
};
} // 命名空间 chihaya
