#include "SponzaApp.h"
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <limits>

#define TINYOBJLOADER_IMPLEMENTATION
#include "tiny_obj_loader.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#pragma comment(lib, "d3dcompiler.lib")

static void ThrowIfFailed(HRESULT hr)
{
    if (FAILED(hr))
        throw std::runtime_error("HRESULT failed");
}

static bool RayTriangleIntersection(const XMFLOAT3& origin,
    const XMFLOAT3& direction, const CollisionTriangle& triangle,
    float& distance)
{
    const XMVECTOR rayOrigin = XMLoadFloat3(&origin);
    const XMVECTOR rayDirection = XMLoadFloat3(&direction);
    const XMVECTOR a = XMLoadFloat3(&triangle.A);
    const XMVECTOR b = XMLoadFloat3(&triangle.B);
    const XMVECTOR c = XMLoadFloat3(&triangle.C);

    const XMVECTOR edge1 = XMVectorSubtract(b, a);
    const XMVECTOR edge2 = XMVectorSubtract(c, a);
    const XMVECTOR p = XMVector3Cross(rayDirection, edge2);
    const float determinant = XMVectorGetX(XMVector3Dot(edge1, p));

    if (std::abs(determinant) < 0.000001f)
        return false;

    const float inverseDeterminant = 1.0f / determinant;
    const XMVECTOR t = XMVectorSubtract(rayOrigin, a);
    const float u = XMVectorGetX(XMVector3Dot(t, p)) * inverseDeterminant;
    if (u < 0.0f || u > 1.0f)
        return false;

    const XMVECTOR q = XMVector3Cross(t, edge1);
    const float v = XMVectorGetX(XMVector3Dot(rayDirection, q)) * inverseDeterminant;
    if (v < 0.0f || u + v > 1.0f)
        return false;

    distance = XMVectorGetX(XMVector3Dot(edge2, q)) * inverseDeterminant;
    return distance > 0.01f;
}

// =============================================================
SponzaApp::SponzaApp(HINSTANCE hInstance)
    : D3DApp(hInstance)
{
    mMainWndCaption = L"Sponza - WASD: move | LMB: shoot | RMB: orbit | F: wireframe";
}

SponzaApp::~SponzaApp()
{
    if (md3dDevice != nullptr)
        FlushCommandQueue();

    if (mObserverLinesMapped)
        mObserverLines->Unmap(0, nullptr);
    if (mTerrainCbMappedData)
        mTerrainConstantBuffer->Unmap(0, nullptr);
    if (mDemoInstanceMappedData)
        mDemoInstanceBuffer->Unmap(0, nullptr);

    if (mCbMappedData)
    {
        mConstantBuffer->Unmap(0, nullptr);
        mCbMappedData = nullptr;
    }

    if (mTessellationCbMappedData)
    {
        mTessellationConstantBuffer->Unmap(0, nullptr);
        mTessellationCbMappedData = nullptr;
    }

    if (mInstanceMappedData)
    {
        mInstanceBuffer->Unmap(0, nullptr);
        mInstanceMappedData = nullptr;
    }

    if (mShadowCbMappedData)
    {
        mShadowConstantBuffer->Unmap(0, nullptr);
        mShadowCbMappedData = nullptr;
    }

    if (mParticleComputeCbMappedData)
    {
        mParticleComputeConstantBuffer->Unmap(0, nullptr);
        mParticleComputeCbMappedData = nullptr;
    }

    if (mParticleRenderCbMappedData)
    {
        mParticleRenderConstantBuffer->Unmap(0, nullptr);
        mParticleRenderCbMappedData = nullptr;
    }
}

// =============================================================
bool SponzaApp::Initialize()
{
    if (!D3DApp::Initialize())
        return false;

    ThrowIfFailed(mDirectCmdListAlloc->Reset());
    ThrowIfFailed(mCommandList->Reset(mDirectCmdListAlloc.Get(), nullptr));

    BuildDescriptorHeap();
    BuildConstantBuffer();
    BuildTessellationConstantBuffer();
    BuildShadowConstantBuffer();
    BuildParticleConstantBuffers();
    BuildShadersAndInputLayout();

    // GBuffer создаётся до PSO, потому что форматы MRT нужны при создании pipeline state.
    mGBuffer.Initialize(md3dDevice.Get(), mClientWidth, mClientHeight,
        mSrvHeap.Get(), kGBufferSrvStart, mCbvSrvUavDescriptorSize);

    BuildRenderingSystem();
    mTemporalAA.Initialize(md3dDevice.Get(), mSrvHeap.Get(), kTemporalSrvStart,
        mCbvSrvUavDescriptorSize, mClientWidth, mClientHeight, mBackBufferFormat);
    BuildShadowResources();
    BuildParticleResources();
    CreateWhiteTexture();
    LoadTessellationTextures();
    LoadModel("sponza/sponza.obj");
    BuildTessellatedSurface();
    BuildCubeGeometry();
    BuildSceneObjects();
    BuildOctree();
    BuildInstanceBuffer();
    BuildLights();
    BuildTerrain();

    ThrowIfFailed(mCommandList->Close());
    ID3D12CommandList* cmdsLists[] = { mCommandList.Get() };
    mCommandQueue->ExecuteCommandLists(1, cmdsLists);
    FlushCommandQueue();

    mVertexUpload.Reset();
    mIndexUpload.Reset();
    mTessellationVertexUpload.Reset();
    mCubeVertexUpload.Reset();
    mCubeIndexUpload.Reset();
    mTextureUploads.clear();
    mTerrainVertexUpload.Reset();
    mTerrainIndexUpload.Reset();
    mParticleInitialUpload.Reset();
    mParticleCounterUpload.Reset();

    BuildCullingObserver();

    return true;
}

// =============================================================
void SponzaApp::OnResize()
{
    D3DApp::OnResize();
    XMMATRIX proj = XMMatrixPerspectiveFovLH(
        XM_PIDIV4, AspectRatio(), 1.f, 30000.f);
    XMStoreFloat4x4(&mProj, proj);

    if (md3dDevice != nullptr && mSrvHeap != nullptr)
    {
        mGBuffer.Resize(md3dDevice.Get(), mClientWidth, mClientHeight,
            mSrvHeap.Get(), kGBufferSrvStart, mCbvSrvUavDescriptorSize);
        if (mTemporalAA.Initialized())
            mTemporalAA.Resize(md3dDevice.Get(), mSrvHeap.Get(), mClientWidth, mClientHeight);
    }
    mResetTemporal = true;
}

void SponzaApp::OnKeyboardInput(WPARAM key)
{
    if (key == 'F')
        mWireframe = !mWireframe;
    else if (key == 'C')
        mFrustumCullingEnabled = !mFrustumCullingEnabled;
    else if (key == 'O')
        mOctreeCullingEnabled = !mOctreeCullingEnabled;
    else if (key == 'P')
        mParticlesEnabled = !mParticlesEnabled;
    else if (key == 'G')
        mGammaCorrectionEnabled = !mGammaCorrectionEnabled;
    else if (key == 'V')
        mVignetteEnabled = !mVignetteEnabled;
    else if (key == 'M')
        mMarkedShadowTextureEnabled = !mMarkedShadowTextureEnabled;
    else if (key == 'T')
        mObserverVisible = !mObserverVisible;
    else if (key == VK_F2)
        mTerrainCulling = !mTerrainCulling;
    else if (key == VK_F3)
    {
        mTaaEnabled = !mTaaEnabled;
        mResetTemporal = true;
    }
    else if (key == VK_F4)
        mShowMotionVectors = !mShowMotionVectors;
    else if (key == VK_F5)
        mTaaClamp = !mTaaClamp;
    else if (key == VK_F6)
        mTaaReprojection = !mTaaReprojection;
    else if (key == VK_F7)
        mDemoMoving = !mDemoMoving;
    else if (key == VK_F8)
    {
        mCameraTarget = { 0.f, 110.f, 1400.f };
        mRadius = 600.f; mPitch = 0.15f; mYaw = 0.25f;
        mResetTemporal = true;
    }
    else if (key == VK_F9)
        mResetTemporal = true;
    else if (key == 'L')
        mTerrainAdaptiveLod = !mTerrainAdaptiveLod;
    else if (key == 'K')
        mTerrainSkirts = !mTerrainSkirts;
    else if (key == 'B')
        mTerrainLodColors = !mTerrainLodColors;
    else if (key == 'H')
    {
        mCameraTarget = { 5896.f, 400.f, 0.f };
        mRadius = 6000.f; mPitch = 0.55f; mYaw = XM_PI;
        mResetTemporal = true;
    }
    else if (key == 'J')
    {
        mCameraTarget = { 0.f, 100.f, 0.f };
        mRadius = 1000.f; mPitch = -0.1f; mYaw = 0.f;
        mResetTemporal = true;
    }

    UpdateWindowCaption();
    SetWindowText(mhMainWnd, mMainWndCaption.c_str());
}

void SponzaApp::OnMouseDown(WPARAM btnState, int x, int y)
{
    if (mObserverVisible && PtInRect(&mObserverScissor, POINT{ x, y }))
        return;

    if (btnState & MK_LBUTTON)
        ShootLight();

    if (btnState & MK_RBUTTON)
    {
        mMouseDown = true;
        mLastMouse.x = x;
        mLastMouse.y = y;
        SetCapture(mhMainWnd);
    }
}

void SponzaApp::OnMouseUp(WPARAM btnState, int x, int y)
{
    if (mMouseDown)
    {
        mMouseDown = false;
        ReleaseCapture();
    }
}

void SponzaApp::OnMouseMove(WPARAM btnState, int x, int y)
{
    if (mMouseDown)
    {
        int dx = x - (int)mLastMouse.x;
        int dy = y - (int)mLastMouse.y;
        mYaw += dx * mMouseSens;
        mPitch += dy * mMouseSens;
        const float limit = XM_PIDIV2 - 0.01f;
        mPitch = std::clamp(mPitch, -limit, limit);
    }
    mLastMouse.x = x;
    mLastMouse.y = y;
}

void SponzaApp::OnMouseWheel(short delta)
{
    POINT cursor;
    if (mObserverVisible && GetCursorPos(&cursor) && ScreenToClient(mhMainWnd, &cursor)
        && PtInRect(&mObserverScissor, cursor))
    {
        mObserverHalfExtent = std::clamp(mObserverHalfExtent * powf(0.85f, delta / 120.f),
            2000.f, 20000.f);
        return;
    }
    mRadius -= delta * mZoomSpeed * 0.01f;
    mRadius = std::clamp(mRadius, 100.f, 20000.f);
}

// =============================================================
void SponzaApp::BuildLights()
{
    mLights = {};
    // Direction of the sun rays: from above toward +X/+Z.  A negative Y is
    // important: the light is above the scene and vase shadows land on the floor.
    mLights.DirLightDir = { 0.35f, -1.0f, 0.25f };
    // Neutral warm daylight keeps the original Sponza textures from turning blue.
    mLights.DirLightColor = { 0.65f, 0.62f, 0.56f };

    const XMFLOAT3 colors[] =
    {
        { 1.0f, 0.35f, 0.20f }, { 1.20f, 0.55f, 1.0f },
        { 1.25f, 1.0f, 0.35f }, { 1.0f, 0.85f, 0.25f },
        { 1.0f, 0.25f, 0.75f }, { 1.35f, 1.0f, 1.0f },
        // Separate warm lamps: above the two outer flower vases.
        { 1.0f, 0.82f, 0.52f }, { 1.0f, 0.82f, 0.52f }
    };

    const XMFLOAT3 positions[] =
    {
        { -600.f, 220.f, -250.f }, { -250.f, 160.f,  320.f },
        {  120.f, 240.f, -420.f }, {  430.f, 180.f,  280.f },
        {  690.f, 260.f,  -80.f }, { -720.f, 190.f,  140.f },
        // Vase centers: sponza_366 and sponza_371 (the extreme left/right ones).
        { -961.f, 300.f, -228.f }, {  834.f, 300.f, -222.f }
    };

    mLights.PointCount = (float)kStaticPointLights;
    for (int i = 0; i < kStaticPointLights; ++i)
    {
        mLights.Points[i].Position = positions[i];
        mLights.Points[i].Radius = i < 6 ? 650.f : 520.f;
        mLights.Points[i].Color = colors[i];
        mLights.Points[i].Intensity = i < 6 ? 2.5f : 8.0f;
    }

    mLights.SpotCount = 1.0f;
    mLights.Spots[0].Position = { 0.f, 650.f, -250.f };
    mLights.Spots[0].Direction = { 0.f, -1.f, 0.25f };
    mLights.Spots[0].Radius = 900.f;
    mLights.Spots[0].SpotPower = 28.f;
    mLights.Spots[0].Color = { 1.0f, 10.95f, 0.75f };
    mLights.Spots[0].Intensity = 8.0f;
}

// =============================================================
void SponzaApp::Update(const GameTimer& gt)
{
    UpdateCameraMovement(gt.DeltaTime());

    mEyePos = {
        mCameraTarget.x + mRadius * cosf(mPitch) * sinf(mYaw),
        mCameraTarget.y + mRadius * sinf(mPitch),
        mCameraTarget.z + mRadius * cosf(mPitch) * cosf(mYaw)
    };

    XMMATRIX world = XMMatrixIdentity();
    XMMATRIX view = XMMatrixLookAtLH(
        XMLoadFloat3(&mEyePos),
        XMLoadFloat3(&mCameraTarget),
        XMVectorSet(0.f, 1.f, 0.f, 0.f));
    XMMATRIX proj = XMLoadFloat4x4(&mProj);

    const XMMATRIX unjitteredViewProj = view * proj;
    XMStoreFloat4x4(&mCurrentViewProj, unjitteredViewProj);
    if (mDemoMoving)
        mDemoTime += gt.DeltaTime();
    mDemoInstance.PositionScale = { sinf(mDemoTime * 1.3f) * 220.f, 110.f, 1400.f, 120.f };
    const bool resetFrame = mResetTemporal;
    if (resetFrame)
    {
        mPreviousViewProj = mCurrentViewProj;
        mDemoInstance.PreviousPositionScale = mDemoInstance.PositionScale;
        mTemporalAA.ResetHistory();
        mTaaFrame = 0;
        mResetTemporal = false;
    }
    memcpy(mDemoInstanceMappedData, &mDemoInstance, sizeof(mDemoInstance));
    XMFLOAT4X4 rasterProjection;
    XMStoreFloat4x4(&rasterProjection, proj);
    if (mTaaEnabled)
    {
        const UINT sample = mTaaFrame++ % 8 + 1;
        rasterProjection._31 += (TemporalAA::Halton(sample, 2) - 0.5f) * 2.f / mClientWidth;
        rasterProjection._32 -= (TemporalAA::Halton(sample, 3) - 0.5f) * 2.f / mClientHeight;
    }
    const XMMATRIX rasterViewProj = view * XMLoadFloat4x4(&rasterProjection);

    mUVOffset.x = fmodf(gt.TotalTime() * mUVScrollSpeed, 1.f);
    mUVOffset.y = fmodf(gt.TotalTime() * mUVScrollSpeed * 0.5f, 1.f);

    UpdateShotLights(gt.DeltaTime());
    UpdateCascades(view, proj);
    UpdateVisibleInstances(view * proj);
    mTerrain.Select(mEyePos, view * proj, mTerrainCulling, mTerrainAdaptiveLod, mTerrainSkirts);
    if (mObserverVisible)
        UpdateCullingObserver(view * proj);

    CBPerObject cb = {};
    XMStoreFloat4x4(&cb.World, XMMatrixTranspose(world));
    XMStoreFloat4x4(&cb.ViewProj, XMMatrixTranspose(rasterViewProj));
    XMStoreFloat4x4(&cb.PreviousWorld, XMMatrixTranspose(world));
    XMStoreFloat4x4(&cb.CurrentViewProj, XMMatrixTranspose(unjitteredViewProj));
    XMStoreFloat4x4(&cb.PreviousViewProj, XMMatrixTranspose(XMLoadFloat4x4(&mPreviousViewProj)));
    cb.ObjectColor = { 1.f, 1.f, 1.f };
    cb.UVScale = mUVScale;
    cb.UVOffset = mUVOffset;
    cb.TessellationMaxFactor = 32.f;
    cb.UseNormalMap = 0.f;
    cb.DisplacementScale = 0.f;
    cb.RenderTargetSize = { static_cast<float>(mClientWidth), static_cast<float>(mClientHeight) };
    memcpy(mCbMappedData, &cb, sizeof(CBPerObject));
    CBPerObject terrainCb = cb;
    terrainCb.UVScale = { 1.f, 1.f };
    terrainCb.UVOffset = { 0.f, 0.f };
    memcpy(mTerrainCbMappedData, &terrainCb, sizeof(terrainCb));

    CBPerObject tessellationCb = cb;
    tessellationCb.UVScale = { 5.f, 5.f };
    tessellationCb.UVOffset = { 0.f, 0.f };
    tessellationCb.UseNormalMap = 1.f;
    tessellationCb.DisplacementScale = 35.f;
    memcpy(mTessellationCbMappedData, &tessellationCb, sizeof(CBPerObject));

    mLights.EyePos = mEyePos;
    XMStoreFloat4x4(&mLights.CameraView, XMMatrixTranspose(view));
    for (UINT i = 0; i < kCascadeCount; ++i)
        mLights.ShadowViewProj[i] = mCascadeLightViewProj[i];
    mLights.CascadeSplits = mCascadeSplits;
    mLights.PostProcess = { mGammaCorrectionEnabled ? 1.0f : 0.0f,
        mVignetteEnabled ? 1.0f : 0.0f,
        mMarkedShadowTextureEnabled ? 1.0f : 0.0f, 0.0f };
    mRenderingSystem.UpdateLights(md3dDevice.Get(), mSrvHeap.Get(),
        kLightCbvIndex, mCbvSrvUavDescriptorSize, mLights);

    CBParticleCompute particleCompute = {};
    particleCompute.DeltaTime = (std::min)(gt.DeltaTime(), 1.0f / 30.0f);
    particleCompute.TotalTime = gt.TotalTime();
    particleCompute.EmitterPosition = { 0.f, 45.f, 0.f };
    memcpy(mParticleComputeCbMappedData, &particleCompute, sizeof(particleCompute));

    XMVECTOR cameraForward = XMVector3Normalize(XMVectorSubtract(
        XMLoadFloat3(&mCameraTarget), XMLoadFloat3(&mEyePos)));
    const XMVECTOR worldUp = XMVectorSet(0.f, 1.f, 0.f, 0.f);
    XMVECTOR cameraRight = XMVector3Normalize(XMVector3Cross(worldUp, cameraForward));
    XMVECTOR cameraUp = XMVector3Normalize(XMVector3Cross(cameraForward, cameraRight));
    CBParticleRender particleRender = {};
    XMStoreFloat4x4(&particleRender.ViewProj, XMMatrixTranspose(rasterViewProj));
    XMStoreFloat3(&particleRender.CameraRight, cameraRight);
    XMStoreFloat3(&particleRender.CameraUp, cameraUp);
    particleRender.EyePosition = mEyePos;
    particleRender.ParticleSize = 15.f;
    particleRender.CurrentViewProj = cb.CurrentViewProj;
    particleRender.PreviousViewProj = cb.PreviousViewProj;
    particleRender.PreviousCameraRight = resetFrame ? particleRender.CameraRight : mPreviousCameraRight;
    particleRender.PreviousCameraUp = resetFrame ? particleRender.CameraUp : mPreviousCameraUp;
    particleRender.FrameTime = particleCompute.DeltaTime;
    mPreviousCameraRight = particleRender.CameraRight;
    mPreviousCameraUp = particleRender.CameraUp;
    memcpy(mParticleRenderCbMappedData, &particleRender, sizeof(particleRender));
    UpdateWindowCaption();
}

// =============================================================
void SponzaApp::Draw(const GameTimer& gt)
{
    ThrowIfFailed(mDirectCmdListAlloc->Reset());
    ThrowIfFailed(mCommandList->Reset(mDirectCmdListAlloc.Get(), nullptr));

    mCommandList->RSSetViewports(1, &mScreenViewport);
    mCommandList->RSSetScissorRects(1, &mScissorRect);

    ID3D12DescriptorHeap* heaps[] = { mSrvHeap.Get() };
    mCommandList->SetDescriptorHeaps(1, heaps);

    DrawShadowMaps();
    mCommandList->RSSetViewports(1, &mScreenViewport);
    mCommandList->RSSetScissorRects(1, &mScissorRect);

    // ---------- 1. Geometry pass: рисуем Sponza в GBuffer ----------
    mRenderingSystem.BeginGeometryPass(mCommandList.Get(), &mGBuffer,
        DepthStencilView(), mWireframe);

    mCommandList->SetGraphicsRootDescriptorTable(
        0, mSrvHeap->GetGPUDescriptorHandleForHeapStart());
    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    mCommandList->IASetVertexBuffers(0, 1, &mVbView);
    mCommandList->IASetIndexBuffer(&mIbView);

    for (auto& sm : mSubMeshes)
    {
        // Root constants capture this material's color, avoiding the old blue Sponza bug.
        mCommandList->SetGraphicsRoot32BitConstants(4, 3, &sm.DiffuseColor, 0);

        CD3DX12_GPU_DESCRIPTOR_HANDLE srvHandle(
            mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
            sm.TextureIndex, mCbvSrvUavDescriptorSize);
        mCommandList->SetGraphicsRootDescriptorTable(1, srvHandle);
        CD3DX12_GPU_DESCRIPTOR_HANDLE whiteHandle(
            mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
            1, mCbvSrvUavDescriptorSize);
        mCommandList->SetGraphicsRootDescriptorTable(2, whiteHandle);
        mCommandList->SetGraphicsRootDescriptorTable(3, whiteHandle);

        mCommandList->DrawIndexedInstanced(sm.IndexCount, 1, sm.IndexStart, 0, 0);
    }

    // ---------- Instanced cubes: frustum culling / octree ----------
    if (mVisibleObjectCount > 0)
    {
        mRenderingSystem.BeginInstancedGeometryPass(mCommandList.Get(), mWireframe);
        mCommandList->SetGraphicsRootDescriptorTable(
            0, mSrvHeap->GetGPUDescriptorHandleForHeapStart());
        CD3DX12_GPU_DESCRIPTOR_HANDLE whiteHandle(
            mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
            1, mCbvSrvUavDescriptorSize);
        mCommandList->SetGraphicsRootDescriptorTable(1, whiteHandle);
        mCommandList->SetGraphicsRootDescriptorTable(2, whiteHandle);
        mCommandList->SetGraphicsRootDescriptorTable(3, whiteHandle);

        const XMFLOAT3 cubeColor = { 0.18f, 0.72f, 1.0f };
        mCommandList->SetGraphicsRoot32BitConstants(4, 3, &cubeColor, 0);
        D3D12_VERTEX_BUFFER_VIEW views[] = { mCubeVbView, mInstanceVbView };
        mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        mCommandList->IASetVertexBuffers(0, 2, views);
        mCommandList->IASetIndexBuffer(&mCubeIbView);
        mCommandList->DrawIndexedInstanced(36, mVisibleObjectCount, 0, 0, 0);
    }

    {
        mRenderingSystem.BeginInstancedGeometryPass(mCommandList.Get(), mWireframe);
        mCommandList->SetGraphicsRootDescriptorTable(0, mSrvHeap->GetGPUDescriptorHandleForHeapStart());
        const CD3DX12_GPU_DESCRIPTOR_HANDLE white(mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
            1, mCbvSrvUavDescriptorSize);
        for (UINT slot = 1; slot <= 3; ++slot)
            mCommandList->SetGraphicsRootDescriptorTable(slot, white);
        const XMFLOAT3 color = { 1.f, 0.28f, 0.06f };
        mCommandList->SetGraphicsRoot32BitConstants(4, 3, &color, 0);
        const D3D12_VERTEX_BUFFER_VIEW views[] = { mCubeVbView, mDemoInstanceView };
        mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        mCommandList->IASetVertexBuffers(0, 2, views);
        mCommandList->IASetIndexBuffer(&mCubeIbView);
        mCommandList->DrawIndexedInstanced(36, 1, 0, 0, 0);
    }

    // ---------- Tessellation pass: displacement + normal map ----------
    mRenderingSystem.BeginTessellationPass(mCommandList.Get(), mWireframe);
    const XMFLOAT3 surfaceColor = { 1.f, 1.f, 1.f };
    mCommandList->SetGraphicsRoot32BitConstants(4, 3, &surfaceColor, 0);

    CD3DX12_GPU_DESCRIPTOR_HANDLE tessellationCbv(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kTessellationCbvIndex, mCbvSrvUavDescriptorSize);
    CD3DX12_GPU_DESCRIPTOR_HANDLE tessellationAlbedo(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kTessellationAlbedoIndex, mCbvSrvUavDescriptorSize);
    CD3DX12_GPU_DESCRIPTOR_HANDLE tessellationNormal(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kTessellationNormalIndex, mCbvSrvUavDescriptorSize);
    CD3DX12_GPU_DESCRIPTOR_HANDLE tessellationDisplacement(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kTessellationDisplacementIndex, mCbvSrvUavDescriptorSize);

    mCommandList->SetGraphicsRootDescriptorTable(0, tessellationCbv);
    mCommandList->SetGraphicsRootDescriptorTable(1, tessellationAlbedo);
    mCommandList->SetGraphicsRootDescriptorTable(2, tessellationNormal);
    mCommandList->SetGraphicsRootDescriptorTable(3, tessellationDisplacement);
    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
    mCommandList->IASetVertexBuffers(0, 1, &mTessellationVbView);
    mCommandList->IASetIndexBuffer(nullptr);
    mCommandList->DrawInstanced(4, 1, 0, 0);

    // ---------- Particle pass: compute update + geometry-shader billboards ----------
    if (mParticlesEnabled)
        DrawParticles();

    DrawTerrain();

    // ---------- 2. Lighting pass: читаем GBuffer и выводим свет на экран ----------
    mGBuffer.TransitionToShaderResources(mCommandList.Get());

    auto toRT = CD3DX12_RESOURCE_BARRIER::Transition(
        CurrentBackBuffer(), D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    mCommandList->ResourceBarrier(1, &toRT);

    mTemporalAA.BeginScene(mCommandList.Get());

    mRenderingSystem.BeginLightingPass(mCommandList.Get(), mSrvHeap.Get(),
        kGBufferSrvStart, kLightCbvIndex, mCbvSrvUavDescriptorSize);
    CD3DX12_GPU_DESCRIPTOR_HANDLE shadowMapSrv(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kShadowMapSrvIndex, mCbvSrvUavDescriptorSize);
    mCommandList->SetGraphicsRootDescriptorTable(2, shadowMapSrv);
    CD3DX12_GPU_DESCRIPTOR_HANDLE markedShadowMapSrv(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kMarkedShadowMapSrvIndex, mCbvSrvUavDescriptorSize);
    mCommandList->SetGraphicsRootDescriptorTable(3, markedShadowMapSrv);
    // Reuse the already loaded brick albedo as the projected shadow texture.
    CD3DX12_GPU_DESCRIPTOR_HANDLE markedShadowTexture(
        mSrvHeap->GetGPUDescriptorHandleForHeapStart(),
        kTessellationAlbedoIndex, mCbvSrvUavDescriptorSize);
    mCommandList->SetGraphicsRootDescriptorTable(4, markedShadowTexture);

    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    mCommandList->IASetVertexBuffers(0, 0, nullptr);
    mCommandList->IASetIndexBuffer(nullptr);
    mCommandList->DrawInstanced(4, 1, 0, 0);

    TemporalSettings temporal;
    temporal.Enabled = mTaaEnabled;
    temporal.ClampHistory = mTaaClamp;
    temporal.Reproject = mTaaReprojection;
    temporal.ShowVelocity = mShowMotionVectors;
    temporal.Gamma = mGammaCorrectionEnabled;
    temporal.Vignette = mVignetteEnabled;
    mTemporalAA.ResolveAndPresent(mCommandList.Get(), mSrvHeap.Get(),
        kGBufferSrvStart + GBuffer::VelocityIndex, CurrentBackBufferView(), temporal);

    if (mObserverVisible)
        DrawCullingObserver();

    auto toPresent = CD3DX12_RESOURCE_BARRIER::Transition(
        CurrentBackBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET,
        D3D12_RESOURCE_STATE_PRESENT);
    mCommandList->ResourceBarrier(1, &toPresent);

    ThrowIfFailed(mCommandList->Close());
    ID3D12CommandList* cmdsLists[] = { mCommandList.Get() };
    mCommandQueue->ExecuteCommandLists(1, cmdsLists);

    ThrowIfFailed(mSwapChain->Present(1, 0));
    mCurrBackBuffer = (mCurrBackBuffer + 1) % kSwapChainBufferCount;
    FlushCommandQueue();
    mPreviousViewProj = mCurrentViewProj;
    mDemoInstance.PreviousPositionScale = mDemoInstance.PositionScale;
}

void SponzaApp::BuildTerrain()
{
    mTerrain.Load("terrain/heightmap.png");
    int colorWidth = 0, colorHeight = 0, channels = 0;
    if (!stbi_info("terrain/colormap.png", &colorWidth, &colorHeight, &channels)
        || colorWidth != mTerrain.Resolution() || colorHeight != mTerrain.Resolution()
        || !LoadTexture("terrain/colormap.png", kTerrainColorSrvIndex))
        throw std::runtime_error("Terrain: colormap missing or dimensions differ from heightmap");
    const UINT vertexBytes = static_cast<UINT>(mTerrain.Vertices.size() * sizeof(TerrainVertex));
    const UINT indexBytes = static_cast<UINT>(mTerrain.Indices.size() * sizeof(uint32_t));
    UploadBufferData(mTerrainVertexBuffer, mTerrainVertexUpload, mTerrain.Vertices.data(),
        vertexBytes, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    UploadBufferData(mTerrainIndexBuffer, mTerrainIndexUpload, mTerrain.Indices.data(),
        indexBytes, D3D12_RESOURCE_STATE_INDEX_BUFFER);
    mTerrainVbView = { mTerrainVertexBuffer->GetGPUVirtualAddress(), vertexBytes, sizeof(TerrainVertex) };
    mTerrainIbView = { mTerrainIndexBuffer->GetGPUVirtualAddress(), indexBytes, DXGI_FORMAT_R32_UINT };
    CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_UPLOAD);
    const UINT cbSize = (sizeof(CBPerObject) + 255) & ~255;
    auto desc = CD3DX12_RESOURCE_DESC::Buffer(cbSize);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mTerrainConstantBuffer)));
    ThrowIfFailed(mTerrainConstantBuffer->Map(0, nullptr,
        reinterpret_cast<void**>(&mTerrainCbMappedData)));
    D3D12_CONSTANT_BUFFER_VIEW_DESC cbv = { mTerrainConstantBuffer->GetGPUVirtualAddress(), cbSize };
    CD3DX12_CPU_DESCRIPTOR_HANDLE handle(mSrvHeap->GetCPUDescriptorHandleForHeapStart(),
        kTerrainCbvIndex, mCbvSrvUavDescriptorSize);
    md3dDevice->CreateConstantBufferView(&cbv, handle);
}

void SponzaApp::DrawTerrain()
{
    mRenderingSystem.BeginTerrainPass(mCommandList.Get(), mWireframe);
    const auto heapStart = mSrvHeap->GetGPUDescriptorHandleForHeapStart();
    mCommandList->SetGraphicsRootDescriptorTable(0, CD3DX12_GPU_DESCRIPTOR_HANDLE(
        heapStart, kTerrainCbvIndex, mCbvSrvUavDescriptorSize));
    mCommandList->SetGraphicsRootDescriptorTable(1, CD3DX12_GPU_DESCRIPTOR_HANDLE(
        heapStart, mTerrainLodColors ? 1 : kTerrainColorSrvIndex, mCbvSrvUavDescriptorSize));
    const CD3DX12_GPU_DESCRIPTOR_HANDLE white(heapStart, 1, mCbvSrvUavDescriptorSize);
    mCommandList->SetGraphicsRootDescriptorTable(2, white);
    mCommandList->SetGraphicsRootDescriptorTable(3, white);
    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    mCommandList->IASetVertexBuffers(0, 1, &mTerrainVbView);
    mCommandList->IASetIndexBuffer(&mTerrainIbView);
    const XMFLOAT3 lodColors[] = {
        { 0.25f, 0.4f, 1.f }, { 0.2f, 0.85f, 1.f }, { 0.25f, 0.9f, 0.3f },
        { 1.f, 0.8f, 0.15f }, { 1.f, 0.25f, 0.2f }
    };
    for (int index : mTerrain.Selected)
    {
        const auto& node = mTerrain.Nodes[index];
        const XMFLOAT3 color = mTerrainLodColors ? lodColors[node.Depth] : XMFLOAT3{ 1.f, 1.f, 1.f };
        mCommandList->SetGraphicsRoot32BitConstants(4, 3, &color, 0);
        const UINT count = node.SurfaceIndexCount + (mTerrainSkirts ? node.SkirtIndexCount : 0);
        mCommandList->DrawIndexedInstanced(count, 1, node.IndexStart, 0, 0);
    }
}

void SponzaApp::BuildCullingObserver()
{
    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto instancesDesc = CD3DX12_RESOURCE_DESC::Buffer(mSceneObjects.size() * sizeof(InstanceData));
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &instancesDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mObserverAllInstances)));
    InstanceData* instances = nullptr;
    D3D12_RANGE noCpuReads = { 0, 0 };
    ThrowIfFailed(mObserverAllInstances->Map(0, &noCpuReads, reinterpret_cast<void**>(&instances)));
    for (size_t i = 0; i < mSceneObjects.size(); ++i)
    {
        const auto& object = mSceneObjects[i];
        instances[i].PositionScale = { object.Position.x, object.Position.y, object.Position.z, object.Scale };
        instances[i].PreviousPositionScale = instances[i].PositionScale;
    }
    mObserverAllInstances->Unmap(0, nullptr);
    mObserverAllInstancesView = { mObserverAllInstances->GetGPUVirtualAddress(),
        static_cast<UINT>(instancesDesc.Width), sizeof(InstanceData) };

    auto linesDesc = CD3DX12_RESOURCE_DESC::Buffer(4 * sizeof(Vertex));
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &linesDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mObserverLines)));
    ThrowIfFailed(mObserverLines->Map(0, &noCpuReads, reinterpret_cast<void**>(&mObserverLinesMapped)));
    mObserverLinesView = { mObserverLines->GetGPUVirtualAddress(),
        static_cast<UINT>(linesDesc.Width), sizeof(Vertex) };
}

void SponzaApp::UpdateCullingObserver(const XMMATRIX& mainViewProj)
{

    const int size = (std::max)(1, (std::min)({ 420, mClientWidth * 3 / 8, mClientHeight / 2 }));
    const int margin = (std::max)(0, (std::min)({ 12, (mClientWidth - size) / 2, (mClientHeight - size) / 2 }));
    const int left = mClientWidth - size - margin;
    mObserverScissor = { left, margin, left + size, margin + size };
    mObserverViewport = { static_cast<float>(left), static_cast<float>(margin),
        static_cast<float>(size), static_cast<float>(size), 0.f, 1.f };

    const XMMATRIX observerView = XMMatrixLookAtLH(XMVectorSet(0.f, 18000.f, 0.f, 1.f),
        XMVectorZero(), XMVectorSet(0.f, 0.f, 1.f, 0.f));
    const float aspect = mObserverViewport.Width / mObserverViewport.Height;
    const XMMATRIX observerProjection = XMMatrixOrthographicLH(2.f * mObserverHalfExtent * aspect,
        2.f * mObserverHalfExtent, 1.f, 50000.f);
    XMStoreFloat4x4(&mObserverViewProj, XMMatrixTranspose(observerView * observerProjection));

    const XMMATRIX inverse = XMMatrixInverse(nullptr, mainViewProj);
    Vertex lines[4] = {};
    for (int i = 0; i < 2; ++i)
    {
        lines[i * 2].Pos = mEyePos;
        const XMVECTOR edge = XMVectorSet(i == 0 ? -1.f : 1.f, 0.f, 1.f, 1.f);
        XMStoreFloat3(&lines[i * 2 + 1].Pos, XMVector3TransformCoord(edge, inverse));
    }
    memcpy(mObserverLinesMapped, lines, sizeof(lines));
}

void SponzaApp::DrawCullingObserver()
{
    const auto rtv = CurrentBackBufferView();
    const float background[] = { 0.025f, 0.035f, 0.05f, 1.f };
    const float borderColor[] = { 0.25f, 0.3f, 0.35f, 1.f };
    const D3D12_RECT border = {
        (std::max)(0L, mObserverScissor.left - 2), (std::max)(0L, mObserverScissor.top - 2),
        (std::min)(static_cast<LONG>(mClientWidth), mObserverScissor.right + 2),
        (std::min)(static_cast<LONG>(mClientHeight), mObserverScissor.bottom + 2) };
    mCommandList->ClearRenderTargetView(rtv, borderColor, 1, &border);
    mCommandList->ClearRenderTargetView(rtv, background, 1, &mObserverScissor);
    mCommandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    mCommandList->RSSetViewports(1, &mObserverViewport);
    mCommandList->RSSetScissorRects(1, &mObserverScissor);

    using Pass = RenderingSystem::ObserverPass;
    mRenderingSystem.BeginObserverPass(mCommandList.Get(), Pass::Scene, mObserverViewProj,
        { 0.13f, 0.18f, 0.22f, 1.f });
    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    mCommandList->IASetVertexBuffers(0, 1, &mVbView);
    mCommandList->IASetIndexBuffer(&mIbView);
    for (const auto& submesh : mSubMeshes)
        mCommandList->DrawIndexedInstanced(submesh.IndexCount, 1, submesh.IndexStart, 0, 0);

    mRenderingSystem.BeginObserverPass(mCommandList.Get(), Pass::Instances, mObserverViewProj,
        { 0.32f, 0.36f, 0.4f, 1.f });
    D3D12_VERTEX_BUFFER_VIEW views[] = { mCubeVbView, mObserverAllInstancesView };
    mCommandList->IASetVertexBuffers(0, 2, views);
    mCommandList->IASetIndexBuffer(&mCubeIbView);
    mCommandList->DrawIndexedInstanced(36, static_cast<UINT>(mSceneObjects.size()), 0, 0, 0);
    if (mVisibleObjectCount > 0)
    {
        mRenderingSystem.BeginObserverPass(mCommandList.Get(), Pass::Instances, mObserverViewProj,
            { 0.05f, 0.9f, 1.f, 1.f });
        views[1] = mInstanceVbView;
        mCommandList->IASetVertexBuffers(0, 2, views);
        mCommandList->DrawIndexedInstanced(36, mVisibleObjectCount, 0, 0, 0);
    }

    mRenderingSystem.BeginObserverPass(mCommandList.Get(), Pass::Lines, mObserverViewProj,
        { 1.f, 0.85f, 0.15f, 1.f });
    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
    mCommandList->IASetVertexBuffers(0, 1, &mObserverLinesView);
    mCommandList->IASetIndexBuffer(nullptr);
    mCommandList->DrawInstanced(4, 1, 0, 0);
    mCommandList->RSSetViewports(1, &mScreenViewport);
    mCommandList->RSSetScissorRects(1, &mScissorRect);
}

void SponzaApp::BuildDescriptorHeap()
{
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
    heapDesc.NumDescriptors = kTotalSrvSlots;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ThrowIfFailed(md3dDevice->CreateDescriptorHeap(
        &heapDesc, IID_PPV_ARGS(&mSrvHeap)));
}

void SponzaApp::BuildConstantBuffer()
{
    UINT cbSize = (sizeof(CBPerObject) + 255) & ~255;

    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto cbDesc = CD3DX12_RESOURCE_DESC::Buffer(cbSize);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &cbDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr, IID_PPV_ARGS(&mConstantBuffer)));

    ThrowIfFailed(mConstantBuffer->Map(0, nullptr,
        reinterpret_cast<void**>(&mCbMappedData)));

    D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc = {};
    cbvDesc.BufferLocation = mConstantBuffer->GetGPUVirtualAddress();
    cbvDesc.SizeInBytes = cbSize;

    md3dDevice->CreateConstantBufferView(
        &cbvDesc,
        mSrvHeap->GetCPUDescriptorHandleForHeapStart());
}

void SponzaApp::BuildTessellationConstantBuffer()
{
    UINT cbSize = (sizeof(CBPerObject) + 255) & ~255;
    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto cbDesc = CD3DX12_RESOURCE_DESC::Buffer(cbSize);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &cbDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr, IID_PPV_ARGS(&mTessellationConstantBuffer)));

    ThrowIfFailed(mTessellationConstantBuffer->Map(0, nullptr,
        reinterpret_cast<void**>(&mTessellationCbMappedData)));

    D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc = {};
    cbvDesc.BufferLocation = mTessellationConstantBuffer->GetGPUVirtualAddress();
    cbvDesc.SizeInBytes = cbSize;
    CD3DX12_CPU_DESCRIPTOR_HANDLE h(
        mSrvHeap->GetCPUDescriptorHandleForHeapStart(),
        kTessellationCbvIndex, mCbvSrvUavDescriptorSize);
    md3dDevice->CreateConstantBufferView(&cbvDesc, h);
}

void SponzaApp::BuildShadowConstantBuffer()
{
    mShadowCbStride = (sizeof(CBShadow) + 255) & ~255;
    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto cbDesc = CD3DX12_RESOURCE_DESC::Buffer(mShadowCbStride * kCascadeCount);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &cbDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&mShadowConstantBuffer)));
    ThrowIfFailed(mShadowConstantBuffer->Map(0, nullptr,
        reinterpret_cast<void**>(&mShadowCbMappedData)));
}

void SponzaApp::BuildParticleConstantBuffers()
{
    const UINT computeCbSize = (sizeof(CBParticleCompute) + 255) & ~255;
    const UINT renderCbSize = (sizeof(CBParticleRender) + 255) & ~255;
    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);

    auto computeDesc = CD3DX12_RESOURCE_DESC::Buffer(computeCbSize);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &computeDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&mParticleComputeConstantBuffer)));
    ThrowIfFailed(mParticleComputeConstantBuffer->Map(0, nullptr,
        reinterpret_cast<void**>(&mParticleComputeCbMappedData)));

    auto renderDesc = CD3DX12_RESOURCE_DESC::Buffer(renderCbSize);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &renderDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&mParticleRenderConstantBuffer)));
    ThrowIfFailed(mParticleRenderConstantBuffer->Map(0, nullptr,
        reinterpret_cast<void**>(&mParticleRenderCbMappedData)));
}

void SponzaApp::BuildParticleResources()
{
    // Buffer 0 starts full.  In ParticleCS it is consumed into buffer 1;
    // on the next frame their roles swap.  Each UAV has its own append/consume counter.
    const UINT particleBytes = kParticleCount * sizeof(ParticleGpu);
    CD3DX12_HEAP_PROPERTIES defaultHeap(D3D12_HEAP_TYPE_DEFAULT);
    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto particleDesc = CD3DX12_RESOURCE_DESC::Buffer(particleBytes,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    auto counterDesc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(UINT),
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

    ThrowIfFailed(md3dDevice->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE,
        &particleDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
        IID_PPV_ARGS(&mParticleBuffers[0])));
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE,
        &particleDesc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
        IID_PPV_ARGS(&mParticleBuffers[1])));
    for (UINT i = 0; i < 2; ++i)
    {
        ThrowIfFailed(md3dDevice->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE,
            &counterDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&mParticleCounters[i])));
    }

    std::array<ParticleGpu, kParticleCount> particles = {};
    for (UINT i = 0; i < kParticleCount; ++i)
    {
        const float seed = static_cast<float>((i * 47) % 101) / 101.0f;
        const float angle = seed * XM_2PI;
        particles[i].Position = { cosf(angle) * (4.f + 16.f * seed),
            45.f + 120.f * seed, sinf(angle) * (4.f + 16.f * seed) };
        particles[i].Velocity = { cosf(angle) * (22.f + 45.f * seed),
            85.f + 90.f * seed, sinf(angle) * (22.f + 45.f * seed) };
        particles[i].Age = seed * 3.5f;
        particles[i].Lifetime = 3.5f + seed * 1.5f;
    }

    auto uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(particleBytes);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &uploadDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&mParticleInitialUpload)));
    void* mapped = nullptr;
    ThrowIfFailed(mParticleInitialUpload->Map(0, nullptr, &mapped));
    memcpy(mapped, particles.data(), particleBytes);
    mParticleInitialUpload->Unmap(0, nullptr);
    mCommandList->CopyBufferRegion(mParticleBuffers[0].Get(), 0,
        mParticleInitialUpload.Get(), 0, particleBytes);

    auto counterUploadDesc = CD3DX12_RESOURCE_DESC::Buffer(2 * sizeof(UINT));
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &counterUploadDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&mParticleCounterUpload)));
    const UINT counters[2] = { kParticleCount, 0 };
    mapped = nullptr;
    ThrowIfFailed(mParticleCounterUpload->Map(0, nullptr, &mapped));
    memcpy(mapped, counters, sizeof(counters));
    mParticleCounterUpload->Unmap(0, nullptr);
    for (UINT i = 0; i < 2; ++i)
        mCommandList->CopyBufferRegion(mParticleCounters[i].Get(), 0,
            mParticleCounterUpload.Get(), i * sizeof(UINT), sizeof(UINT));

    auto particleReady = CD3DX12_RESOURCE_BARRIER::Transition(mParticleBuffers[0].Get(),
        D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    mCommandList->ResourceBarrier(1, &particleReady);
    D3D12_RESOURCE_BARRIER counterReady[2] =
    {
        CD3DX12_RESOURCE_BARRIER::Transition(mParticleCounters[0].Get(),
            D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        CD3DX12_RESOURCE_BARRIER::Transition(mParticleCounters[1].Get(),
            D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
    };
    mCommandList->ResourceBarrier(2, counterReady);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    srvDesc.Format = DXGI_FORMAT_UNKNOWN;
    srvDesc.Buffer.NumElements = kParticleCount;
    srvDesc.Buffer.StructureByteStride = sizeof(ParticleGpu);

    D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
    uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    uavDesc.Format = DXGI_FORMAT_UNKNOWN;
    uavDesc.Buffer.NumElements = kParticleCount;
    uavDesc.Buffer.StructureByteStride = sizeof(ParticleGpu);
    uavDesc.Buffer.CounterOffsetInBytes = 0;
    for (UINT i = 0; i < 2; ++i)
    {
        CD3DX12_CPU_DESCRIPTOR_HANDLE srv(mSrvHeap->GetCPUDescriptorHandleForHeapStart(),
            kParticleBufferSrvStart + i, mCbvSrvUavDescriptorSize);
        CD3DX12_CPU_DESCRIPTOR_HANDLE uav(mSrvHeap->GetCPUDescriptorHandleForHeapStart(),
            kParticleBufferUavStart + i, mCbvSrvUavDescriptorSize);
        md3dDevice->CreateShaderResourceView(mParticleBuffers[i].Get(), &srvDesc, srv);
        md3dDevice->CreateUnorderedAccessView(mParticleBuffers[i].Get(),
            mParticleCounters[i].Get(), &uavDesc, uav);
    }
}

void SponzaApp::BuildShadowResources()
{
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kShadowMapSize;
    desc.Height = kShadowMapSize;
    desc.DepthOrArraySize = kCascadeCount;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc = { 1, 0 };
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clearValue = { DXGI_FORMAT_D32_FLOAT, { 1.0f, 0 } };
    CD3DX12_HEAP_PROPERTIES defaultHeap(D3D12_HEAP_TYPE_DEFAULT);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE,
        &desc, D3D12_RESOURCE_STATE_GENERIC_READ, &clearValue,
        IID_PPV_ARGS(&mShadowMap)));
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE,
        &desc, D3D12_RESOURCE_STATE_GENERIC_READ, &clearValue,
        IID_PPV_ARGS(&mMarkedShadowMap)));

    D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
    dsvHeapDesc.NumDescriptors = kCascadeCount;
    dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    ThrowIfFailed(md3dDevice->CreateDescriptorHeap(&dsvHeapDesc,
        IID_PPV_ARGS(&mShadowDsvHeap)));
    ThrowIfFailed(md3dDevice->CreateDescriptorHeap(&dsvHeapDesc,
        IID_PPV_ARGS(&mMarkedShadowDsvHeap)));
    const UINT dsvSize = md3dDevice->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    for (UINT i = 0; i < kCascadeCount; ++i)
    {
        D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
        dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
        dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        dsvDesc.Texture2DArray.FirstArraySlice = i;
        dsvDesc.Texture2DArray.ArraySize = 1;
        CD3DX12_CPU_DESCRIPTOR_HANDLE handle(
            mShadowDsvHeap->GetCPUDescriptorHandleForHeapStart(), i, dsvSize);
        md3dDevice->CreateDepthStencilView(mShadowMap.Get(), &dsvDesc, handle);
        CD3DX12_CPU_DESCRIPTOR_HANDLE markedHandle(
            mMarkedShadowDsvHeap->GetCPUDescriptorHandleForHeapStart(), i, dsvSize);
        md3dDevice->CreateDepthStencilView(mMarkedShadowMap.Get(), &dsvDesc, markedHandle);
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2DArray.ArraySize = kCascadeCount;
    srvDesc.Texture2DArray.MipLevels = 1;
    CD3DX12_CPU_DESCRIPTOR_HANDLE srvHandle(
        mSrvHeap->GetCPUDescriptorHandleForHeapStart(), kShadowMapSrvIndex,
        mCbvSrvUavDescriptorSize);
    md3dDevice->CreateShaderResourceView(mShadowMap.Get(), &srvDesc, srvHandle);
    CD3DX12_CPU_DESCRIPTOR_HANDLE markedSrvHandle(
        mSrvHeap->GetCPUDescriptorHandleForHeapStart(), kMarkedShadowMapSrvIndex,
        mCbvSrvUavDescriptorSize);
    md3dDevice->CreateShaderResourceView(mMarkedShadowMap.Get(), &srvDesc, markedSrvHandle);

    mShadowViewport = { 0.0f, 0.0f, (float)kShadowMapSize, (float)kShadowMapSize, 0.0f, 1.0f };
    mShadowScissor = { 0, 0, (LONG)kShadowMapSize, (LONG)kShadowMapSize };
}

void SponzaApp::UpdateCascades(const XMMATRIX& view, const XMMATRIX& proj)
{
    const float nearZ = 1.0f;
    const float farZ = 5000.0f;
    const float lambda = 0.75f;
    float splits[kCascadeCount] = {};
    for (UINT i = 0; i < kCascadeCount; ++i)
    {
        const float p = float(i + 1) / float(kCascadeCount);
        const float logarithmic = nearZ * powf(farZ / nearZ, p);
        const float uniform = nearZ + (farZ - nearZ) * p;
        splits[i] = lambda * logarithmic + (1.0f - lambda) * uniform;
    }
    mCascadeSplits = { splits[0], splits[1], splits[2], farZ };

    XMVECTOR forward = XMVector3Normalize(XMVectorSubtract(
        XMLoadFloat3(&mCameraTarget), XMLoadFloat3(&mEyePos)));
    XMVECTOR worldUp = XMVectorSet(0.f, 1.f, 0.f, 0.f);
    XMVECTOR right = XMVector3Normalize(XMVector3Cross(worldUp, forward));
    XMVECTOR up = XMVector3Normalize(XMVector3Cross(forward, right));
    const float tanHalfFov = tanf(XM_PIDIV4 * 0.5f);
    const float aspect = AspectRatio();
    const XMVECTOR lightDirection = XMVector3Normalize(XMLoadFloat3(&mLights.DirLightDir));

    float previousSplit = nearZ;
    for (UINT cascade = 0; cascade < kCascadeCount; ++cascade)
    {
        XMVECTOR corners[8];
        UINT cornerIndex = 0;
        for (float distance : { previousSplit, splits[cascade] })
        {
            const float halfHeight = distance * tanHalfFov;
            const float halfWidth = halfHeight * aspect;
            XMVECTOR center = XMVectorAdd(XMLoadFloat3(&mEyePos), XMVectorScale(forward, distance));
            XMVECTOR horizontal = XMVectorScale(right, halfWidth);
            XMVECTOR vertical = XMVectorScale(up, halfHeight);
            corners[cornerIndex++] = XMVectorSubtract(XMVectorSubtract(center, horizontal), vertical);
            corners[cornerIndex++] = XMVectorSubtract(XMVectorAdd(center, horizontal), vertical);
            corners[cornerIndex++] = XMVectorAdd(XMVectorAdd(center, horizontal), vertical);
            corners[cornerIndex++] = XMVectorAdd(XMVectorSubtract(center, horizontal), vertical);
        }
        previousSplit = splits[cascade];

        XMVECTOR center = XMVectorZero();
        for (const XMVECTOR& corner : corners) center = XMVectorAdd(center, corner);
        center = XMVectorScale(center, 1.0f / 8.0f);
        XMVECTOR lightUp = (fabsf(XMVectorGetY(lightDirection)) > 0.95f)
            ? XMVectorSet(0.f, 0.f, 1.f, 0.f) : worldUp;
        XMMATRIX lightView = XMMatrixLookAtLH(XMVectorSubtract(center,
            XMVectorScale(lightDirection, 6000.0f)), center, lightUp);

        XMFLOAT3 minimum = { FLT_MAX, FLT_MAX, FLT_MAX };
        XMFLOAT3 maximum = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (const XMVECTOR& corner : corners)
        {
            XMFLOAT3 p;
            XMStoreFloat3(&p, XMVector3TransformCoord(corner, lightView));
            minimum.x = (std::min)(minimum.x, p.x); minimum.y = (std::min)(minimum.y, p.y); minimum.z = (std::min)(minimum.z, p.z);
            maximum.x = (std::max)(maximum.x, p.x); maximum.y = (std::max)(maximum.y, p.y); maximum.z = (std::max)(maximum.z, p.z);
        }
        const float zPadding = 1000.0f;
        XMMATRIX lightProj = XMMatrixOrthographicOffCenterLH(minimum.x, maximum.x,
            minimum.y, maximum.y, (std::max)(0.1f, minimum.z - zPadding), maximum.z + zPadding);
        XMStoreFloat4x4(&mCascadeLightViewProj[cascade], XMMatrixTranspose(lightView * lightProj));
        CBShadow shadow = { mCascadeLightViewProj[cascade] };
        memcpy(mShadowCbMappedData + cascade * mShadowCbStride, &shadow, sizeof(CBShadow));
    }
}

void SponzaApp::DrawShadowMaps()
{
    auto toDepth = CD3DX12_RESOURCE_BARRIER::Transition(mShadowMap.Get(),
        D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    auto markedToDepth = CD3DX12_RESOURCE_BARRIER::Transition(mMarkedShadowMap.Get(),
        D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    D3D12_RESOURCE_BARRIER toDepthBarriers[] = { toDepth, markedToDepth };
    mCommandList->ResourceBarrier(_countof(toDepthBarriers), toDepthBarriers);
    const UINT dsvSize = md3dDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    for (UINT cascade = 0; cascade < kCascadeCount; ++cascade)
    {
        // The standard CSM intentionally omits marked vases. Their silhouette is
        // written to the second map below and becomes a projected texture mask.
        CD3DX12_CPU_DESCRIPTOR_HANDLE dsv(mShadowDsvHeap->GetCPUDescriptorHandleForHeapStart(),
            cascade, dsvSize);
        mRenderingSystem.BeginShadowPass(mCommandList.Get(), dsv, mShadowViewport, mShadowScissor);
        mCommandList->SetGraphicsRootConstantBufferView(0,
            mShadowConstantBuffer->GetGPUVirtualAddress() + cascade * mShadowCbStride);
        mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        mCommandList->IASetVertexBuffers(0, 1, &mVbView);
        mCommandList->IASetIndexBuffer(&mIbView);
        for (const auto& submesh : mSubMeshes)
            if (!submesh.MarkedShadowCaster)
                mCommandList->DrawIndexedInstanced(submesh.IndexCount, 1, submesh.IndexStart, 0, 0);

        // Shadow casters must not disappear when outside the main camera's frustum.
        mCommandList->IASetVertexBuffers(0, 1, &mTerrainVbView);
        mCommandList->IASetIndexBuffer(&mTerrainIbView);
        for (const auto& node : mTerrain.Nodes)
            if (node.Depth == TerrainMesh::MaxDepth)
                mCommandList->DrawIndexedInstanced(node.SurfaceIndexCount, 1, node.IndexStart, 0, 0);

        CD3DX12_CPU_DESCRIPTOR_HANDLE markedDsv(
            mMarkedShadowDsvHeap->GetCPUDescriptorHandleForHeapStart(), cascade, dsvSize);
        mRenderingSystem.BeginShadowPass(mCommandList.Get(), markedDsv,
            mShadowViewport, mShadowScissor);
        mCommandList->SetGraphicsRootConstantBufferView(0,
            mShadowConstantBuffer->GetGPUVirtualAddress() + cascade * mShadowCbStride);
        mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        mCommandList->IASetVertexBuffers(0, 1, &mVbView);
        mCommandList->IASetIndexBuffer(&mIbView);
        for (const auto& submesh : mSubMeshes)
            if (submesh.MarkedShadowCaster)
                mCommandList->DrawIndexedInstanced(submesh.IndexCount, 1, submesh.IndexStart, 0, 0);
    }
    auto toRead = CD3DX12_RESOURCE_BARRIER::Transition(mShadowMap.Get(),
        D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_GENERIC_READ);
    auto markedToRead = CD3DX12_RESOURCE_BARRIER::Transition(mMarkedShadowMap.Get(),
        D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_GENERIC_READ);
    D3D12_RESOURCE_BARRIER toReadBarriers[] = { toRead, markedToRead };
    mCommandList->ResourceBarrier(_countof(toReadBarriers), toReadBarriers);
}

void SponzaApp::DrawParticles()
{
    const UINT inputBuffer = mParticleCurrentBuffer;
    const UINT outputBuffer = 1 - inputBuffer;

    // GPU only: every thread consumes one old particle and appends one updated particle.
    mRenderingSystem.BeginParticleCompute(mCommandList.Get(), mSrvHeap.Get(),
        kParticleBufferUavStart + inputBuffer, kParticleBufferUavStart + outputBuffer,
        mCbvSrvUavDescriptorSize,
        mParticleComputeConstantBuffer->GetGPUVirtualAddress());
    mCommandList->Dispatch(kParticleCount / kParticleThreadsPerGroup, 1, 1);

    D3D12_RESOURCE_BARRIER uavBarriers[2] =
    {
        CD3DX12_RESOURCE_BARRIER::UAV(mParticleBuffers[inputBuffer].Get()),
        CD3DX12_RESOURCE_BARRIER::UAV(mParticleBuffers[outputBuffer].Get())
    };
    mCommandList->ResourceBarrier(2, uavBarriers);

    mParticleCurrentBuffer = outputBuffer;
    auto toSrv = CD3DX12_RESOURCE_BARRIER::Transition(mParticleBuffers[mParticleCurrentBuffer].Get(),
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    mCommandList->ResourceBarrier(1, &toSrv);

    mRenderingSystem.BeginParticlePass(mCommandList.Get(), &mGBuffer, DepthStencilView(),
        mSrvHeap.Get(), kParticleBufferSrvStart + mParticleCurrentBuffer,
        mCbvSrvUavDescriptorSize,
        mParticleRenderConstantBuffer->GetGPUVirtualAddress());
    mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
    mCommandList->IASetVertexBuffers(0, 0, nullptr);
    mCommandList->IASetIndexBuffer(nullptr);
    mCommandList->DrawInstanced(kParticleCount, 1, 0, 0);

    auto toUav = CD3DX12_RESOURCE_BARRIER::Transition(mParticleBuffers[mParticleCurrentBuffer].Get(),
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    mCommandList->ResourceBarrier(1, &toUav);
}

// =============================================================
void SponzaApp::BuildShadersAndInputLayout()
{
    mInputLayout =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0,
          D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
          D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24,
          D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    mInstancedInputLayout = mInputLayout;
    mInstancedInputLayout.push_back(
        { "INSTANCE_DATA", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0,
          D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 });
    mInstancedInputLayout.push_back(
        { "PREV_INSTANCE_DATA", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16,
          D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 });
}

void SponzaApp::BuildRenderingSystem()
{
    mRenderingSystem.Initialize(md3dDevice.Get(), mBackBufferFormat,
        mDepthStencilFormat, mInputLayout, mInstancedInputLayout, &mGBuffer);
}

// =============================================================
void SponzaApp::UploadBufferData(ComPtr<ID3D12Resource>& dest,
    ComPtr<ID3D12Resource>& upload,
    const void* data, UINT byteSize,
    D3D12_RESOURCE_STATES finalState)
{
    CD3DX12_HEAP_PROPERTIES defHeap(D3D12_HEAP_TYPE_DEFAULT);
    CD3DX12_HEAP_PROPERTIES upHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto bufDesc = CD3DX12_RESOURCE_DESC::Buffer(byteSize);

    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &defHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr, IID_PPV_ARGS(&dest)));

    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &upHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr, IID_PPV_ARGS(&upload)));

    void* mapped = nullptr;
    upload->Map(0, nullptr, &mapped);
    memcpy(mapped, data, byteSize);
    upload->Unmap(0, nullptr);

    mCommandList->CopyBufferRegion(dest.Get(), 0, upload.Get(), 0, byteSize);

    auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        dest.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
    mCommandList->ResourceBarrier(1, &barrier);
}

// =============================================================
void SponzaApp::CreateWhiteTexture()
{
    UINT32 white = 0xFFFFFFFF;

    D3D12_RESOURCE_DESC texDesc = {};
    texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width = 1;
    texDesc.Height = 1;
    texDesc.DepthOrArraySize = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texDesc.SampleDesc = { 1, 0 };

    CD3DX12_HEAP_PROPERTIES defHeap(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> tex;
    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &defHeap, D3D12_HEAP_FLAG_NONE, &texDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr, IID_PPV_ARGS(&tex)));

    UINT64 uploadSize = 0;
    md3dDevice->GetCopyableFootprints(&texDesc, 0, 1, 0,
        nullptr, nullptr, nullptr, &uploadSize);

    CD3DX12_HEAP_PROPERTIES upHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
    ComPtr<ID3D12Resource> upload;
    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &upHeap, D3D12_HEAP_FLAG_NONE, &upDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr, IID_PPV_ARGS(&upload)));

    D3D12_SUBRESOURCE_DATA subData = {};
    subData.pData = &white;
    subData.RowPitch = 4;
    subData.SlicePitch = 4;
    UpdateSubresources(mCommandList.Get(), tex.Get(), upload.Get(), 0, 0, 1, &subData);

    auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        tex.Get(),
        D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    mCommandList->ResourceBarrier(1, &barrier);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;

    CD3DX12_CPU_DESCRIPTOR_HANDLE hWhite(
        mSrvHeap->GetCPUDescriptorHandleForHeapStart(),
        1, mCbvSrvUavDescriptorSize);
    md3dDevice->CreateShaderResourceView(tex.Get(), &srvDesc, hWhite);

    mTextures.push_back(tex);
    mTextureUploads.push_back(upload);
}

void SponzaApp::LoadTessellationTextures()
{
    if (!LoadTexture("tessellation/bricks2.jpg", kTessellationAlbedoIndex)
        || !LoadTexture("tessellation/bricks2_normal.jpg", kTessellationNormalIndex)
        || !LoadTexture("tessellation/bricks2_disp.jpg", kTessellationDisplacementIndex))
    {
        throw std::runtime_error("Failed to load tessellation textures");
    }
}

// =============================================================
bool SponzaApp::LoadTexture(const std::string& path, int heapIndex)
{
    int w, h, channels;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!pixels)
        return false;

    D3D12_RESOURCE_DESC texDesc = {};
    texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width = (UINT)w;
    texDesc.Height = (UINT)h;
    texDesc.DepthOrArraySize = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texDesc.SampleDesc = { 1, 0 };

    CD3DX12_HEAP_PROPERTIES defHeap(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> tex;
    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &defHeap, D3D12_HEAP_FLAG_NONE, &texDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr, IID_PPV_ARGS(&tex)));

    UINT64 uploadSize = 0;
    md3dDevice->GetCopyableFootprints(&texDesc, 0, 1, 0,
        nullptr, nullptr, nullptr, &uploadSize);

    CD3DX12_HEAP_PROPERTIES upHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
    ComPtr<ID3D12Resource> upload;
    ThrowIfFailed(md3dDevice->CreateCommittedResource(
        &upHeap, D3D12_HEAP_FLAG_NONE, &upDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr, IID_PPV_ARGS(&upload)));

    D3D12_SUBRESOURCE_DATA subData = {};
    subData.pData = pixels;
    subData.RowPitch = (LONG_PTR)w * 4;
    subData.SlicePitch = subData.RowPitch * h;
    UpdateSubresources(mCommandList.Get(), tex.Get(), upload.Get(), 0, 0, 1, &subData);

    stbi_image_free(pixels);

    auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        tex.Get(),
        D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    mCommandList->ResourceBarrier(1, &barrier);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;

    CD3DX12_CPU_DESCRIPTOR_HANDLE hTex(
        mSrvHeap->GetCPUDescriptorHandleForHeapStart(),
        heapIndex, mCbvSrvUavDescriptorSize);
    md3dDevice->CreateShaderResourceView(tex.Get(), &srvDesc, hTex);

    mTextures.push_back(tex);
    mTextureUploads.push_back(upload);
    return true;
}

void SponzaApp::ShootLight()
{
    const XMVECTOR direction = XMVector3Normalize(
        XMVectorSubtract(XMLoadFloat3(&mCameraTarget), XMLoadFloat3(&mEyePos)));

    XMFLOAT3 rayDirection;
    XMStoreFloat3(&rayDirection, direction);

    XMFLOAT3 hitPoint;
    if (!FindRayHit(mEyePos, rayDirection, hitPoint))
        return;

    if ((int)mShotLights.size() == kMaxShotLights)
        mShotLights.erase(mShotLights.begin());

    static const XMFLOAT3 colors[] =
    {
        { 1.0f, 0.20f, 0.10f }, { 0.15f, 0.45f, 1.0f },
        { 1.0f, 0.80f, 0.12f }, { 0.90f, 0.15f, 0.85f }
    };

    ShotLight shot;
    shot.Position = mEyePos;
    shot.Target = {
        hitPoint.x - rayDirection.x * 2.f,
        hitPoint.y - rayDirection.y * 2.f,
        hitPoint.z - rayDirection.z * 2.f
    };
    shot.Color = colors[mNextShotColor++ % _countof(colors)];
    mShotLights.push_back(shot);
}

void SponzaApp::UpdateShotLights(float deltaTime)
{
    for (ShotLight& shot : mShotLights)
    {
        if (shot.Stuck)
            continue;

        XMVECTOR toTarget = XMVectorSubtract(
            XMLoadFloat3(&shot.Target), XMLoadFloat3(&shot.Position));
        const float distance = XMVectorGetX(XMVector3Length(toTarget));
        const float step = shot.Speed * deltaTime;

        if (distance <= step)
        {
            shot.Position = shot.Target;
            shot.Stuck = true;
        }
        else
        {
            toTarget = XMVectorScale(XMVector3Normalize(toTarget), step);
            XMStoreFloat3(&shot.Position,
                XMVectorAdd(XMLoadFloat3(&shot.Position), toTarget));
        }
    }

    mLights.PointCount = (float)(kStaticPointLights + mShotLights.size());
    for (size_t i = 0; i < mShotLights.size(); ++i)
    {
        const ShotLight& shot = mShotLights[i];
        PointLight& light = mLights.Points[kStaticPointLights + i];
        light.Position = shot.Position;
        light.Radius = shot.Radius;
        light.Color = shot.Color;
        light.Intensity = shot.Intensity;
    }
}

void SponzaApp::UpdateCameraMovement(float deltaTime)
{
    const bool forwardPressed = (GetAsyncKeyState('W') & 0x8000) != 0;
    const bool backwardPressed = (GetAsyncKeyState('S') & 0x8000) != 0;
    const bool leftPressed = (GetAsyncKeyState('A') & 0x8000) != 0;
    const bool rightPressed = (GetAsyncKeyState('D') & 0x8000) != 0;

    if (!forwardPressed && !backwardPressed && !leftPressed && !rightPressed)
        return;

    XMVECTOR forward = XMVector3Normalize(XMVectorSubtract(
        XMLoadFloat3(&mCameraTarget), XMLoadFloat3(&mEyePos)));
    const XMVECTOR up = XMVectorSet(0.f, 1.f, 0.f, 0.f);
    const XMVECTOR right = XMVector3Normalize(XMVector3Cross(up, forward));
    XMVECTOR movement = XMVectorZero();

    if (forwardPressed) movement = XMVectorAdd(movement, forward);
    if (backwardPressed) movement = XMVectorSubtract(movement, forward);
    if (rightPressed) movement = XMVectorAdd(movement, right);
    if (leftPressed) movement = XMVectorSubtract(movement, right);

    const float speedMultiplier = (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 4.f : 1.f;
    movement = XMVectorScale(XMVector3Normalize(movement), mCameraSpeed * speedMultiplier * deltaTime);
    XMStoreFloat3(&mCameraTarget,
        XMVectorAdd(XMLoadFloat3(&mCameraTarget), movement));
}

bool SponzaApp::FindRayHit(const XMFLOAT3& origin, const XMFLOAT3& direction,
    XMFLOAT3& hitPoint) const
{
    float closestDistance = (std::numeric_limits<float>::max)();
    bool found = false;

    for (const CollisionTriangle& triangle : mCollisionTriangles)
    {
        float distance = 0.f;
        if (RayTriangleIntersection(origin, direction, triangle, distance)
            && distance < closestDistance)
        {
            closestDistance = distance;
            found = true;
        }
    }

    if (!found)
        return false;

    hitPoint = {
        origin.x + direction.x * closestDistance,
        origin.y + direction.y * closestDistance,
        origin.z + direction.z * closestDistance
    };
    return true;
}

void SponzaApp::BuildTessellatedSurface()
{
    // Площадка пола внутри Sponza. X и Z задают её границы,
    // Y - высоту пола в координатах модели.
    const float extent = 700.f;
    const float height = 10.f;
    const Vertex vertices[4] =
    {
        { {-extent, height, -extent}, {0.f, 1.f, 0.f}, {0.f, 0.f} },
        { { extent, height, -extent}, {0.f, 1.f, 0.f}, {1.f, 0.f} },
        { {-extent, height,  extent}, {0.f, 1.f, 0.f}, {0.f, 1.f} },
        { { extent, height,  extent}, {0.f, 1.f, 0.f}, {1.f, 1.f} }
    };

    UploadBufferData(mTessellationVertexBuffer, mTessellationVertexUpload,
        vertices, sizeof(vertices), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);

    mTessellationVbView.BufferLocation = mTessellationVertexBuffer->GetGPUVirtualAddress();
    mTessellationVbView.SizeInBytes = sizeof(vertices);
    mTessellationVbView.StrideInBytes = sizeof(Vertex);
}

void SponzaApp::BuildCubeGeometry()
{
    const Vertex vertices[] =
    {
        {{-0.5f,-0.5f,-0.5f},{ 0, 0,-1},{0,1}}, {{ 0.5f,-0.5f,-0.5f},{ 0, 0,-1},{1,1}},
        {{ 0.5f, 0.5f,-0.5f},{ 0, 0,-1},{1,0}}, {{-0.5f, 0.5f,-0.5f},{ 0, 0,-1},{0,0}},
        {{ 0.5f,-0.5f, 0.5f},{ 0, 0, 1},{0,1}}, {{-0.5f,-0.5f, 0.5f},{ 0, 0, 1},{1,1}},
        {{-0.5f, 0.5f, 0.5f},{ 0, 0, 1},{1,0}}, {{ 0.5f, 0.5f, 0.5f},{ 0, 0, 1},{0,0}},
        {{-0.5f, 0.5f,-0.5f},{ 0, 1, 0},{0,1}}, {{ 0.5f, 0.5f,-0.5f},{ 0, 1, 0},{1,1}},
        {{ 0.5f, 0.5f, 0.5f},{ 0, 1, 0},{1,0}}, {{-0.5f, 0.5f, 0.5f},{ 0, 1, 0},{0,0}},
        {{-0.5f,-0.5f, 0.5f},{ 0,-1, 0},{0,1}}, {{ 0.5f,-0.5f, 0.5f},{ 0,-1, 0},{1,1}},
        {{ 0.5f,-0.5f,-0.5f},{ 0,-1, 0},{1,0}}, {{-0.5f,-0.5f,-0.5f},{ 0,-1, 0},{0,0}},
        {{-0.5f,-0.5f, 0.5f},{-1, 0, 0},{0,1}}, {{-0.5f,-0.5f,-0.5f},{-1, 0, 0},{1,1}},
        {{-0.5f, 0.5f,-0.5f},{-1, 0, 0},{1,0}}, {{-0.5f, 0.5f, 0.5f},{-1, 0, 0},{0,0}},
        {{ 0.5f,-0.5f,-0.5f},{ 1, 0, 0},{0,1}}, {{ 0.5f,-0.5f, 0.5f},{ 1, 0, 0},{1,1}},
        {{ 0.5f, 0.5f, 0.5f},{ 1, 0, 0},{1,0}}, {{ 0.5f, 0.5f,-0.5f},{ 1, 0, 0},{0,0}},
    };
    const std::uint16_t indices[] =
    {
        0,1,2, 0,2,3, 4,5,6, 4,6,7, 8,9,10, 8,10,11,
        12,13,14, 12,14,15, 16,17,18, 16,18,19, 20,21,22, 20,22,23
    };

    UploadBufferData(mCubeVertexBuffer, mCubeVertexUpload, vertices, sizeof(vertices),
        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    UploadBufferData(mCubeIndexBuffer, mCubeIndexUpload, indices, sizeof(indices),
        D3D12_RESOURCE_STATE_INDEX_BUFFER);

    mCubeVbView = { mCubeVertexBuffer->GetGPUVirtualAddress(), sizeof(vertices), sizeof(Vertex) };
    mCubeIbView.BufferLocation = mCubeIndexBuffer->GetGPUVirtualAddress();
    mCubeIbView.SizeInBytes = sizeof(indices);
    mCubeIbView.Format = DXGI_FORMAT_R16_UINT;
}

void SponzaApp::BuildSceneObjects()
{
    constexpr int side = 48;
    mSceneObjects.reserve(side * side);
    unsigned int randomState = 0x1234ABCDu;
    auto random01 = [&randomState]()
    {
        randomState = randomState * 1664525u + 1013904223u;
        return float((randomState >> 8) & 0x00FFFFFFu) / float(0x01000000u);
    };

    for (int z = 0; z < side; ++z)
    {
        for (int x = 0; x < side; ++x)
        {
            const float scale = 18.f + random01() * 34.f;
            const float px = (x - (side - 1) * 0.5f) * 175.f + (random01() - 0.5f) * 70.f;
            const float pz = (z - (side - 1) * 0.5f) * 175.f + (random01() - 0.5f) * 70.f;
            const float py = -70.f + scale * 0.5f;
            SceneObject object = {};
            object.Position = { px, py, pz };
            object.Scale = scale;
            object.Bounds = { object.Position, { scale * 0.5f, scale * 0.5f, scale * 0.5f } };
            mSceneObjects.push_back(object);
        }
    }
    mVisibleInstances.reserve(mSceneObjects.size());
}

void SponzaApp::BuildOctree()
{
    mOctreeRoot = std::make_unique<OctreeNode>();
    mOctreeRoot->Bounds = { { 0.f, 200.f, 0.f }, { 4400.f, 1000.f, 4400.f } };
    mOctreeRoot->ObjectIndices.resize(mSceneObjects.size());
    for (UINT i = 0; i < mSceneObjects.size(); ++i)
        mOctreeRoot->ObjectIndices[i] = i;
    SubdivideOctree(*mOctreeRoot, 0);
}

void SponzaApp::BuildInstanceBuffer()
{
    const UINT byteSize = static_cast<UINT>(sizeof(InstanceData) * mSceneObjects.size());
    CD3DX12_HEAP_PROPERTIES uploadHeap(D3D12_HEAP_TYPE_UPLOAD);
    auto bufferDesc = CD3DX12_RESOURCE_DESC::Buffer(byteSize);
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &bufferDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&mInstanceBuffer)));
    ThrowIfFailed(mInstanceBuffer->Map(0, nullptr, reinterpret_cast<void**>(&mInstanceMappedData)));
    mInstanceVbView.BufferLocation = mInstanceBuffer->GetGPUVirtualAddress();
    mInstanceVbView.SizeInBytes = byteSize;
    mInstanceVbView.StrideInBytes = sizeof(InstanceData);
    auto demoDesc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(InstanceData));
    ThrowIfFailed(md3dDevice->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
        &demoDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mDemoInstanceBuffer)));
    ThrowIfFailed(mDemoInstanceBuffer->Map(0, nullptr, reinterpret_cast<void**>(&mDemoInstanceMappedData)));
    mDemoInstanceView = { mDemoInstanceBuffer->GetGPUVirtualAddress(), sizeof(InstanceData), sizeof(InstanceData) };
}

std::array<FrustumPlane, 6> SponzaApp::ExtractFrustumPlanes(const XMMATRIX& viewProj) const
{
    XMFLOAT4X4 m;
    XMStoreFloat4x4(&m, viewProj);
    auto makePlane = [](float x, float y, float z, float w)
    {
        const float length = sqrtf(x * x + y * y + z * z);
        return FrustumPlane{ { x / length, y / length, z / length }, w / length };
    };
    return
    {
        makePlane(m._11 + m._14, m._21 + m._24, m._31 + m._34, m._41 + m._44),
        makePlane(-m._11 + m._14, -m._21 + m._24, -m._31 + m._34, -m._41 + m._44),
        makePlane(m._12 + m._14, m._22 + m._24, m._32 + m._34, m._42 + m._44),
        makePlane(-m._12 + m._14, -m._22 + m._24, -m._32 + m._34, -m._42 + m._44),
        makePlane(m._13, m._23, m._33, m._43),
        makePlane(-m._13 + m._14, -m._23 + m._24, -m._33 + m._34, -m._43 + m._44)
    };
}

bool SponzaApp::IntersectsFrustum(const BoundingBox& box,
    const std::array<FrustumPlane, 6>& planes) const
{
    for (const FrustumPlane& plane : planes)
    {
        const float radius = fabsf(plane.Normal.x) * box.Extents.x
            + fabsf(plane.Normal.y) * box.Extents.y
            + fabsf(plane.Normal.z) * box.Extents.z;
        const float distance = plane.Normal.x * box.Center.x
            + plane.Normal.y * box.Center.y + plane.Normal.z * box.Center.z
            + plane.Distance;
        if (distance + radius < 0.f)
            return false;
    }
    return true;
}

void SponzaApp::SubdivideOctree(OctreeNode& node, int depth)
{
    if (node.ObjectIndices.size() <= 24 || depth >= 5)
        return;

    const XMFLOAT3 childExtents = { node.Bounds.Extents.x * 0.5f,
        node.Bounds.Extents.y * 0.5f, node.Bounds.Extents.z * 0.5f };
    for (int i = 0; i < 8; ++i)
    {
        const XMFLOAT3 center =
        {
            node.Bounds.Center.x + ((i & 1) ? childExtents.x : -childExtents.x),
            node.Bounds.Center.y + ((i & 2) ? childExtents.y : -childExtents.y),
            node.Bounds.Center.z + ((i & 4) ? childExtents.z : -childExtents.z)
        };
        node.Children[i] = std::make_unique<OctreeNode>();
        node.Children[i]->Bounds = { center, childExtents };
    }

    std::vector<UINT> remaining;
    for (UINT objectIndex : node.ObjectIndices)
    {
        const BoundingBox& box = mSceneObjects[objectIndex].Bounds;
        int childIndex = 0;
        const float minX = box.Center.x - box.Extents.x, maxX = box.Center.x + box.Extents.x;
        const float minY = box.Center.y - box.Extents.y, maxY = box.Center.y + box.Extents.y;
        const float minZ = box.Center.z - box.Extents.z, maxZ = box.Center.z + box.Extents.z;
        if (maxX <= node.Bounds.Center.x) {} else if (minX >= node.Bounds.Center.x) childIndex |= 1; else { remaining.push_back(objectIndex); continue; }
        if (maxY <= node.Bounds.Center.y) {} else if (minY >= node.Bounds.Center.y) childIndex |= 2; else { remaining.push_back(objectIndex); continue; }
        if (maxZ <= node.Bounds.Center.z) {} else if (minZ >= node.Bounds.Center.z) childIndex |= 4; else { remaining.push_back(objectIndex); continue; }
        node.Children[childIndex]->ObjectIndices.push_back(objectIndex);
    }
    node.ObjectIndices = std::move(remaining);
    for (auto& child : node.Children)
        if (!child->ObjectIndices.empty())
            SubdivideOctree(*child, depth + 1);
}

void SponzaApp::QueryOctree(const OctreeNode& node,
    const std::array<FrustumPlane, 6>& planes, std::vector<UINT>& visible) const
{
    if (!IntersectsFrustum(node.Bounds, planes))
        return;

    for (UINT objectIndex : node.ObjectIndices)
        if (IntersectsFrustum(mSceneObjects[objectIndex].Bounds, planes))
            visible.push_back(objectIndex);

    for (const auto& child : node.Children)
        if (child)
            QueryOctree(*child, planes, visible);
}

void SponzaApp::UpdateVisibleInstances(const XMMATRIX& viewProj)
{
    std::vector<UINT> visible;
    visible.reserve(mSceneObjects.size());
    if (!mFrustumCullingEnabled)
    {
        for (UINT i = 0; i < mSceneObjects.size(); ++i)
            visible.push_back(i);
    }
    else
    {
        const auto planes = ExtractFrustumPlanes(viewProj);
        if (mOctreeCullingEnabled)
            QueryOctree(*mOctreeRoot, planes, visible);
        else
            for (UINT i = 0; i < mSceneObjects.size(); ++i)
                if (IntersectsFrustum(mSceneObjects[i].Bounds, planes))
                    visible.push_back(i);
    }

    mVisibleInstances.clear();
    for (UINT objectIndex : visible)
    {
        const SceneObject& object = mSceneObjects[objectIndex];
        const XMFLOAT4 transform = { object.Position.x, object.Position.y, object.Position.z, object.Scale };
        mVisibleInstances.push_back({ transform, transform });
    }
    mVisibleObjectCount = static_cast<UINT>(mVisibleInstances.size());
    if (mVisibleObjectCount > 0)
        memcpy(mInstanceMappedData, mVisibleInstances.data(),
            sizeof(InstanceData) * mVisibleObjectCount);
}

void SponzaApp::UpdateWindowCaption()
{
    const auto& ts = mTerrain.Stats;
    const std::wstring terrainCaption = L"Terrain: " + std::to_wstring(ts.Tiles)
        + L" tiles, " + std::to_wstring(ts.Triangles) + L" tris | F2 cull "
        + (mTerrainCulling ? L"ON" : L"OFF") + L" | L LOD "
        + (mTerrainAdaptiveLod ? L"adaptive" : L"MAX") + L" | K skirts "
        + (mTerrainSkirts ? L"ON" : L"OFF") + L" | B colors | H/J camera | ";
    const std::wstring taaCaption = L"TAA F3:" + std::wstring(mTaaEnabled ? L"ON" : L"OFF")
        + L" F4:motion " + (mShowMotionVectors ? L"ON" : L"OFF")
        + L" F5:clamp " + (mTaaClamp ? L"ON" : L"OFF")
        + L" F6:reproject " + (mTaaReprojection ? L"ON" : L"OFF")
        + L" F7:object " + (mDemoMoving ? L"moving" : L"paused")
        + L" F8:demo F9:reset | ";
    mMainWndCaption = taaCaption + terrainCaption + L"Sponza - WASD+Shift: move | LMB: shoot | RMB: orbit | T: observer "
        + std::wstring(mObserverVisible ? L"ON" : L"OFF")
        + L" | F: wireframe"
        L" | C: culling " + std::wstring(mFrustumCullingEnabled ? L"ON" : L"OFF")
        + L" | O: octree " + std::wstring(mOctreeCullingEnabled ? L"ON" : L"OFF")
        + L" | P: particles " + std::wstring(mParticlesEnabled ? L"ON" : L"OFF")
        + L" | G: gamma " + std::wstring(mGammaCorrectionEnabled ? L"ON" : L"OFF")
        + L" | V: vignette " + std::wstring(mVignetteEnabled ? L"ON" : L"OFF")
        + L" | M: vase shadow texture "
        + std::wstring(mMarkedShadowTextureEnabled ? L"ON" : L"OFF")
        + L" | cubes: " + std::to_wstring(mVisibleObjectCount)
        + L"/" + std::to_wstring(mSceneObjects.size());
}

// =============================================================
void SponzaApp::LoadModel(const std::string& objPath)
{
    tinyobj::attrib_t                attrib;
    std::vector<tinyobj::shape_t>    shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;

    std::string baseDir =
        objPath.substr(0, objPath.find_last_of("/\\") + 1);

    bool ok = tinyobj::LoadObj(
        &attrib, &shapes, &materials,
        &warn, &err,
        objPath.c_str(), baseDir.c_str());

    if (!ok) throw std::runtime_error("Failed to load OBJ");

    std::vector<Vertex>   allVerts;
    std::vector<uint32_t> allIndices;

    for (auto& shape : shapes)
    {
        SubMesh sm;
        sm.IndexStart = (UINT)allIndices.size();
        sm.DiffuseColor = { 1.f, 1.f, 1.f };
        sm.TextureIndex = 1;

        int matId = -1;
        if (!shape.mesh.material_ids.empty())
            matId = shape.mesh.material_ids[0];

        if (matId >= 0 && matId < (int)materials.size())
        {
            auto& mat = materials[matId];

            // The small flower vases from the task screenshot are the marked casters.
            // They receive a separate shadow map instead of the ordinary CSM map.
            sm.MarkedShadowCaster = mat.diffuse_texname.find("vase_plant") != std::string::npos;

            sm.DiffuseColor = {
                mat.diffuse[0] > 0.01f ? mat.diffuse[0] : 1.f,
                mat.diffuse[1] > 0.01f ? mat.diffuse[1] : 1.f,
                mat.diffuse[2] > 0.01f ? mat.diffuse[2] : 1.f
            };

            std::string texName = mat.diffuse_texname;
            if (!texName.empty())
            {
                for (char& c : texName)
                    if (c == '\\') c = '/';

                std::string fullPath = baseDir + texName;

                auto it = mTextureMap.find(fullPath);
                if (it != mTextureMap.end())
                {
                    sm.TextureIndex = it->second;
                }
                else if (mNextTexSlot < 1 + 1 + kMaxTextures)
                {
                    int slot = mNextTexSlot;
                    if (LoadTexture(fullPath, slot))
                    {
                        mNextTexSlot++;
                        mTextureMap[fullPath] = slot;
                        sm.TextureIndex = slot;
                    }
                    else
                    {
                        sm.TextureIndex = 1;
                    }
                }
            }
        }

        for (auto& idx : shape.mesh.indices)
        {
            Vertex v = {};

            v.Pos = {
                attrib.vertices[3 * idx.vertex_index + 0],
                attrib.vertices[3 * idx.vertex_index + 1],
                attrib.vertices[3 * idx.vertex_index + 2]
            };

            if (idx.normal_index >= 0)
            {
                v.Normal = {
                    attrib.normals[3 * idx.normal_index + 0],
                    attrib.normals[3 * idx.normal_index + 1],
                    attrib.normals[3 * idx.normal_index + 2]
                };
            }

            if (idx.texcoord_index >= 0)
            {
                v.TexC = {
                    attrib.texcoords[2 * idx.texcoord_index + 0],
                    1.f - attrib.texcoords[2 * idx.texcoord_index + 1]
                };
            }

            allIndices.push_back((uint32_t)allVerts.size());
            allVerts.push_back(v);
        }

        sm.IndexCount = (UINT)allIndices.size() - sm.IndexStart;
        mSubMeshes.push_back(sm);
    }

    UINT vbSize = (UINT)(allVerts.size() * sizeof(Vertex));
    UINT ibSize = (UINT)(allIndices.size() * sizeof(uint32_t));

    mCollisionTriangles.clear();
    mCollisionTriangles.reserve(allIndices.size() / 3);
    for (size_t i = 0; i + 2 < allIndices.size(); i += 3)
    {
        mCollisionTriangles.push_back({
            allVerts[allIndices[i + 0]].Pos,
            allVerts[allIndices[i + 1]].Pos,
            allVerts[allIndices[i + 2]].Pos
        });
    }

    UploadBufferData(mVertexBuffer, mVertexUpload,
        allVerts.data(), vbSize,
        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);

    UploadBufferData(mIndexBuffer, mIndexUpload,
        allIndices.data(), ibSize,
        D3D12_RESOURCE_STATE_INDEX_BUFFER);

    mVbView.BufferLocation = mVertexBuffer->GetGPUVirtualAddress();
    mVbView.SizeInBytes = vbSize;
    mVbView.StrideInBytes = sizeof(Vertex);

    mIbView.BufferLocation = mIndexBuffer->GetGPUVirtualAddress();
    mIbView.SizeInBytes = ibSize;
    mIbView.Format = DXGI_FORMAT_R32_UINT;
}

void SponzaApp::BuildGeometry()
{
    LoadModel("sponza/sponza.obj");
}
