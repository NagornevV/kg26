#pragma once

#include <d3d12.h>
#include <DirectXMath.h>
#include <wrl/client.h>
#include "d3dx12.h"

struct TemporalSettings
{
    DirectX::XMFLOAT4 Sampling = {};
    UINT Enabled = 1;
    UINT ClampHistory = 1;
    UINT Reproject = 1;
    UINT ShowVelocity = 0;
    UINT Gamma = 1;
    UINT Vignette = 1;
    UINT Padding[2] = {};
};

static_assert(sizeof(TemporalSettings) == 48, "CBTemporal layout must match HLSL");

class TemporalAA
{
public:
    static constexpr DXGI_FORMAT ColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    static float Halton(UINT index, UINT base);
    void Initialize(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap,
        UINT srvStart, UINT descriptorSize, UINT width, UINT height, DXGI_FORMAT outputFormat);
    void Resize(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap, UINT width, UINT height);
    void ResetHistory() { mHistoryValid = false; }
    bool Initialized() const { return mRootSignature != nullptr; }
    bool HistoryValid() const { return mHistoryValid; }
    void BeginScene(ID3D12GraphicsCommandList* commands);
    void ResolveAndPresent(ID3D12GraphicsCommandList* commands,
        ID3D12DescriptorHeap* srvHeap, UINT velocitySrv,
        D3D12_CPU_DESCRIPTOR_HANDLE output, TemporalSettings settings);

private:
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(UINT index) const;
    Microsoft::WRL::ComPtr<ID3D12Resource> mTextures[3];
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> mRtvHeap;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> mRootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> mResolvePSO, mPresentPSO;
    UINT mSrvStart = 0, mSrvSize = 0, mRtvSize = 0;
    UINT mWidth = 0, mHeight = 0, mReadHistory = 0;
    bool mHistoryValid = false;
};
