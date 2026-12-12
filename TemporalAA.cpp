#include "TemporalAA.h"
#include <d3dcompiler.h>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

static void CheckTemporal(HRESULT result)
{
    if (FAILED(result)) throw std::runtime_error("TemporalAA resource/pipeline creation failed");
}

float TemporalAA::Halton(UINT index, UINT base)
{
    float result = 0.f, fraction = 1.f;
    while (index > 0)
    {
        fraction /= base;
        result += fraction * (index % base);
        index /= base;
    }
    return result;
}

void TemporalAA::Initialize(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap,
    UINT srvStart, UINT descriptorSize, UINT width, UINT height, DXGI_FORMAT outputFormat)
{
    mSrvStart = srvStart;
    mSrvSize = descriptorSize;
    mRtvSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    CD3DX12_DESCRIPTOR_RANGE ranges[3];
    CD3DX12_ROOT_PARAMETER parameters[4];
    for (UINT i = 0; i < 3; ++i)
    {
        ranges[i].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, i);
        parameters[i].InitAsDescriptorTable(1, &ranges[i], D3D12_SHADER_VISIBILITY_PIXEL);
    }
    parameters[3].InitAsConstants(sizeof(TemporalSettings) / sizeof(UINT), 0,
        0, D3D12_SHADER_VISIBILITY_PIXEL);
    D3D12_STATIC_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    CD3DX12_ROOT_SIGNATURE_DESC rootDesc(4, parameters, 1, &sampler,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
    ComPtr<ID3DBlob> root, errors;
    CheckTemporal(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
        &root, &errors));
    CheckTemporal(device->CreateRootSignature(0, root->GetBufferPointer(), root->GetBufferSize(),
        IID_PPV_ARGS(&mRootSignature)));
    auto compile = [](const char* entry, const char* profile)
    {
        ComPtr<ID3DBlob> code, diagnostics;
        const HRESULT result = D3DCompileFromFile(L"shaders/TemporalAA.hlsl", nullptr,
            D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS,
            0, &code, &diagnostics);
        if (FAILED(result))
            throw std::runtime_error(std::string("TemporalAA shader ") + entry + ": "
                + (diagnostics ? static_cast<const char*>(diagnostics->GetBufferPointer()) : "file missing"));
        return code;
    };
    const auto vs = compile("TemporalVS", "vs_5_0");
    const auto resolve = compile("ResolvePS", "ps_5_0");
    const auto present = compile("PresentPS", "ps_5_0");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {};
    pipeline.pRootSignature = mRootSignature.Get();
    pipeline.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pipeline.PS = { resolve->GetBufferPointer(), resolve->GetBufferSize() };
    pipeline.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
    pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pipeline.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
    pipeline.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
    pipeline.DepthStencilState.DepthEnable = false;
    pipeline.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    pipeline.SampleMask = UINT_MAX;
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = ColorFormat;
    pipeline.SampleDesc.Count = 1;
    CheckTemporal(device->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(&mResolvePSO)));
    pipeline.PS = { present->GetBufferPointer(), present->GetBufferSize() };
    pipeline.RTVFormats[0] = outputFormat;
    CheckTemporal(device->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(&mPresentPSO)));
    D3D12_DESCRIPTOR_HEAP_DESC heap = {};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = 3;
    CheckTemporal(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&mRtvHeap)));
    Resize(device, srvHeap, width, height);
}

D3D12_CPU_DESCRIPTOR_HANDLE TemporalAA::Rtv(UINT index) const
{
    return CD3DX12_CPU_DESCRIPTOR_HANDLE(mRtvHeap->GetCPUDescriptorHandleForHeapStart(), index, mRtvSize);
}

void TemporalAA::Resize(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap, UINT width, UINT height)
{
    if (width == 0 || height == 0) return;
    mWidth = width; mHeight = height; mReadHistory = 0;
    ResetHistory();
    CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
    const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(ColorFormat, width, height,
        1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    D3D12_CLEAR_VALUE clear = {};
    clear.Format = ColorFormat;
    for (UINT i = 0; i < 3; ++i)
    {
        mTextures[i].Reset();
        CheckTemporal(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &clear, IID_PPV_ARGS(&mTextures[i])));
        device->CreateRenderTargetView(mTextures[i].Get(), nullptr, Rtv(i));
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = ColorFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(mTextures[i].Get(), &srv,
            CD3DX12_CPU_DESCRIPTOR_HANDLE(srvHeap->GetCPUDescriptorHandleForHeapStart(),
                mSrvStart + i, mSrvSize));
    }
}

void TemporalAA::BeginScene(ID3D12GraphicsCommandList* commands)
{
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(mTextures[0].Get(),
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    commands->ResourceBarrier(1, &barrier);
    const float clear[] = { 0.f, 0.f, 0.f, 0.f };
    const auto target = Rtv(0);
    commands->ClearRenderTargetView(target, clear, 0, nullptr);
    commands->OMSetRenderTargets(1, &target, false, nullptr);
}

void TemporalAA::ResolveAndPresent(ID3D12GraphicsCommandList* commands,
    ID3D12DescriptorHeap* srvHeap, UINT velocitySrv,
    D3D12_CPU_DESCRIPTOR_HANDLE output, TemporalSettings settings)
{
    const UINT writeHistory = 1 - mReadHistory;
    D3D12_RESOURCE_BARRIER barriers[] = {
        CD3DX12_RESOURCE_BARRIER::Transition(mTextures[0].Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        CD3DX12_RESOURCE_BARRIER::Transition(mTextures[1 + writeHistory].Get(),
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
    };
    commands->ResourceBarrier(2, barriers);
    settings.Sampling = { 1.f / mWidth, 1.f / mHeight, 0.1f, mHistoryValid ? 1.f : 0.f };
    commands->SetGraphicsRootSignature(mRootSignature.Get());
    commands->SetPipelineState(mResolvePSO.Get());
    auto bind = [&](UINT slot, UINT srv)
    {
        commands->SetGraphicsRootDescriptorTable(slot,
            CD3DX12_GPU_DESCRIPTOR_HANDLE(srvHeap->GetGPUDescriptorHandleForHeapStart(), srv, mSrvSize));
    };
    bind(0, mSrvStart);
    bind(1, mSrvStart + 1 + mReadHistory);
    bind(2, velocitySrv);
    commands->SetGraphicsRoot32BitConstants(3, sizeof(settings) / sizeof(UINT), &settings, 0);
    commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    commands->IASetVertexBuffers(0, 0, nullptr);
    commands->IASetIndexBuffer(nullptr);
    const auto historyTarget = Rtv(1 + writeHistory);
    commands->OMSetRenderTargets(1, &historyTarget, false, nullptr);
    commands->DrawInstanced(4, 1, 0, 0);
    const auto ready = CD3DX12_RESOURCE_BARRIER::Transition(mTextures[1 + writeHistory].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    commands->ResourceBarrier(1, &ready);
    commands->SetPipelineState(mPresentPSO.Get());
    bind(0, mSrvStart + 1 + writeHistory);
    commands->OMSetRenderTargets(1, &output, false, nullptr);
    commands->DrawInstanced(4, 1, 0, 0);
    mReadHistory = writeHistory;
    mHistoryValid = settings.Enabled != 0;
}
