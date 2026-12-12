#pragma once

#include "D3DApp.h"
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <vector>
#include <string>
#include <unordered_map>
#include <array>
#include <memory>
#include "GBuffer.h"
#include "RenderingSystem.h"
#include "TerrainMesh.h"
#include "TemporalAA.h"

using namespace DirectX;

struct Vertex
{
    XMFLOAT3 Pos;
    XMFLOAT3 Normal;
    XMFLOAT2 TexC;
};

struct SubMesh
{
    UINT     IndexStart;
    UINT     IndexCount;
    XMFLOAT3 DiffuseColor;
    int      TextureIndex;
    // Only vase_plant meshes cast into the separate textured-shadow map.
    bool     MarkedShadowCaster = false;
};

struct CollisionTriangle
{
    XMFLOAT3 A;
    XMFLOAT3 B;
    XMFLOAT3 C;
};

struct ShotLight
{
    XMFLOAT3 Position;
    XMFLOAT3 Target;
    XMFLOAT3 Color;
    float Radius = 260.f;
    float Intensity = 12.f;
    float Speed = 1400.f;
    bool Stuck = false;
};

struct BoundingBox
{
    XMFLOAT3 Center;
    XMFLOAT3 Extents;
};

struct SceneObject
{
    XMFLOAT3 Position;
    float Scale;
    BoundingBox Bounds;
};

struct InstanceData
{
    XMFLOAT4 PositionScale;
    XMFLOAT4 PreviousPositionScale;
};

struct FrustumPlane
{
    XMFLOAT3 Normal;
    float Distance;
};

struct OctreeNode
{
    BoundingBox Bounds;
    std::vector<UINT> ObjectIndices;
    std::array<std::unique_ptr<OctreeNode>, 8> Children;
};

struct CBPerObject
{
    XMFLOAT4X4 World;
    XMFLOAT4X4 ViewProj;
    XMFLOAT3   ObjectColor; float Pad0;
    XMFLOAT2   UVScale;
    XMFLOAT2   UVOffset;
    float      TessellationMaxFactor;
    XMFLOAT3   TessellationPadding;
    float      UseNormalMap;
    float      DisplacementScale;
    XMFLOAT2   RenderTargetSize;
    XMFLOAT4X4 PreviousWorld;
    XMFLOAT4X4 CurrentViewProj;
    XMFLOAT4X4 PreviousViewProj;
};

struct CBShadow
{
    XMFLOAT4X4 LightViewProj;
};

// Один элемент двух GPU StructuredBuffer. Эти данные обновляются только в ParticleCS.
struct ParticleGpu
{
    XMFLOAT3 Position; float Age;
    XMFLOAT3 Velocity; float Lifetime;
};

struct CBParticleCompute
{
    float DeltaTime;
    float TotalTime;
    XMFLOAT2 Padding0;
    XMFLOAT3 EmitterPosition; float Padding1;
};

struct CBParticleRender
{
    XMFLOAT4X4 ViewProj;
    XMFLOAT3 CameraRight; float ParticleSize;
    XMFLOAT3 CameraUp;    float Padding0;
    XMFLOAT3 EyePosition; float Padding1;
    XMFLOAT4X4 CurrentViewProj;
    XMFLOAT4X4 PreviousViewProj;
    XMFLOAT3 PreviousCameraRight; float FrameTime;
    XMFLOAT3 PreviousCameraUp; float Padding2;
};

class SponzaApp : public D3DApp
{
public:
    SponzaApp(HINSTANCE hInstance);
    ~SponzaApp();

    bool Initialize() override;

    void OnMouseDown(WPARAM btnState, int x, int y);
    void OnMouseUp(WPARAM btnState, int x, int y);
    void OnMouseMove(WPARAM btnState, int x, int y);
    void OnMouseWheel(short delta);

    // Клавиатура - переключение wireframe
    void OnKeyboardInput(WPARAM key) override;

protected:
    void OnResize() override;
    void Update(const GameTimer& gt) override;
    void Draw(const GameTimer& gt)   override;

private:
    void BuildDescriptorHeap();
    void BuildConstantBuffer();
    void BuildTessellationConstantBuffer();
    void BuildShadowResources();
    void BuildShadowConstantBuffer();
    void BuildParticleConstantBuffers();
    void BuildParticleResources();
    void BuildShadersAndInputLayout();
    void BuildGeometry();
    void BuildTessellatedSurface();
    void BuildCubeGeometry();
    void BuildSceneObjects();
    void BuildOctree();
    void BuildInstanceBuffer();
    void BuildRenderingSystem();
    void BuildLights();
    void BuildTerrain();
    void DrawTerrain();

    void LoadModel(const std::string& objPath);
    bool LoadTexture(const std::string& path, int heapIndex);
    void CreateWhiteTexture();
    void LoadTessellationTextures();
    void ShootLight();
    void UpdateShotLights(float deltaTime);
    void UpdateCameraMovement(float deltaTime);
    void UpdateVisibleInstances(const XMMATRIX& viewProj);
    void UpdateWindowCaption();
    void UpdateCascades(const XMMATRIX& view, const XMMATRIX& proj);
    void DrawShadowMaps();
    void DrawParticles();
    void BuildCullingObserver();
    void UpdateCullingObserver(const XMMATRIX& mainViewProj);
    void DrawCullingObserver();
    bool IntersectsFrustum(const BoundingBox& box,
        const std::array<FrustumPlane, 6>& planes) const;
    std::array<FrustumPlane, 6> ExtractFrustumPlanes(const XMMATRIX& viewProj) const;
    void SubdivideOctree(OctreeNode& node, int depth);
    void QueryOctree(const OctreeNode& node,
        const std::array<FrustumPlane, 6>& planes,
        std::vector<UINT>& visible) const;
    bool FindRayHit(const XMFLOAT3& origin, const XMFLOAT3& direction,
        XMFLOAT3& hitPoint) const;

    void UploadBufferData(ComPtr<ID3D12Resource>& dest,
        ComPtr<ID3D12Resource>& upload,
        const void* data, UINT byteSize,
        D3D12_RESOURCE_STATES finalState);

private:
    static const int kMaxTextures = 128;
    // Six scene lights plus two bright lamps above the outer flower vases.
    static const int kStaticPointLights = 8;
    static const int kMaxShotLights = 16 - kStaticPointLights;
    static const int kGBufferSrvStart = 2 + kMaxTextures;
    static const int kLightCbvIndex = kGBufferSrvStart + GBuffer::BufferCount;
    static const int kTessellationAlbedoIndex = kLightCbvIndex + 1;
    static const int kTessellationNormalIndex = kTessellationAlbedoIndex + 1;
    static const int kTessellationDisplacementIndex = kTessellationNormalIndex + 1;
    static const int kTessellationCbvIndex = kTessellationDisplacementIndex + 1;
    static const int kShadowMapSrvIndex = kTessellationCbvIndex + 1;
    static const int kMarkedShadowMapSrvIndex = kShadowMapSrvIndex + 1;
    static const int kParticleBufferSrvStart = kMarkedShadowMapSrvIndex + 1;
    static const int kParticleBufferUavStart = kParticleBufferSrvStart + 2;
    static const int kTerrainColorSrvIndex = kParticleBufferUavStart + 2;
    static const int kTerrainCbvIndex = kTerrainColorSrvIndex + 1;
    static const int kTemporalSrvStart = kTerrainCbvIndex + 1;
    static const int kTotalSrvSlots = kTemporalSrvStart + 3;
    static const UINT kCascadeCount = 3;
    static const UINT kShadowMapSize = 2048;
    static const UINT kParticleCount = 512;
    static const UINT kParticleThreadsPerGroup = 64;

    ComPtr<ID3D12DescriptorHeap> mSrvHeap;
    TerrainMesh mTerrain;
    ComPtr<ID3D12Resource> mTerrainVertexBuffer, mTerrainIndexBuffer;
    ComPtr<ID3D12Resource> mTerrainVertexUpload, mTerrainIndexUpload;
    ComPtr<ID3D12Resource> mTerrainConstantBuffer;
    BYTE* mTerrainCbMappedData = nullptr;
    D3D12_VERTEX_BUFFER_VIEW mTerrainVbView = {};
    D3D12_INDEX_BUFFER_VIEW mTerrainIbView = {};
    bool mTerrainCulling = true;
    bool mTerrainAdaptiveLod = true;
    bool mTerrainSkirts = true;
    bool mTerrainLodColors = false;

    std::vector<ComPtr<ID3D12Resource>>  mTextures;
    std::vector<ComPtr<ID3D12Resource>>  mTextureUploads;
    std::unordered_map<std::string, int> mTextureMap;
    int mNextTexSlot = 2;

    ComPtr<ID3D12Resource>   mVertexBuffer;
    ComPtr<ID3D12Resource>   mIndexBuffer;
    ComPtr<ID3D12Resource>   mVertexUpload;
    ComPtr<ID3D12Resource>   mIndexUpload;
    D3D12_VERTEX_BUFFER_VIEW mVbView = {};
    D3D12_INDEX_BUFFER_VIEW  mIbView = {};
    std::vector<SubMesh>     mSubMeshes;
    std::vector<CollisionTriangle> mCollisionTriangles;

    ComPtr<ID3D12Resource>   mTessellationVertexBuffer;
    ComPtr<ID3D12Resource>   mTessellationVertexUpload;
    D3D12_VERTEX_BUFFER_VIEW mTessellationVbView = {};

    ComPtr<ID3D12Resource>   mCubeVertexBuffer;
    ComPtr<ID3D12Resource>   mCubeIndexBuffer;
    ComPtr<ID3D12Resource>   mCubeVertexUpload;
    ComPtr<ID3D12Resource>   mCubeIndexUpload;
    D3D12_VERTEX_BUFFER_VIEW mCubeVbView = {};
    D3D12_INDEX_BUFFER_VIEW  mCubeIbView = {};

    ComPtr<ID3D12Resource>   mInstanceBuffer;
    BYTE*                     mInstanceMappedData = nullptr;
    ComPtr<ID3D12Resource> mDemoInstanceBuffer;
    BYTE* mDemoInstanceMappedData = nullptr;
    D3D12_VERTEX_BUFFER_VIEW mDemoInstanceView = {};
    InstanceData mDemoInstance = {};
    float mDemoTime = 0.f;
    D3D12_VERTEX_BUFFER_VIEW mInstanceVbView = {};
    std::vector<SceneObject> mSceneObjects;
    std::vector<InstanceData> mVisibleInstances;
    std::unique_ptr<OctreeNode> mOctreeRoot;
    UINT mVisibleObjectCount = 0;

    ComPtr<ID3D12Resource> mConstantBuffer;
    BYTE* mCbMappedData = nullptr;
    ComPtr<ID3D12Resource> mTessellationConstantBuffer;
    BYTE* mTessellationCbMappedData = nullptr;

    ComPtr<ID3D12Resource> mShadowMap;
    ComPtr<ID3D12DescriptorHeap> mShadowDsvHeap;
    // A second depth map contains only the marked flower-vase casters.
    ComPtr<ID3D12Resource> mMarkedShadowMap;
    ComPtr<ID3D12DescriptorHeap> mMarkedShadowDsvHeap;
    ComPtr<ID3D12Resource> mShadowConstantBuffer;
    BYTE* mShadowCbMappedData = nullptr;
    UINT mShadowCbStride = 0;
    D3D12_VIEWPORT mShadowViewport = {};
    D3D12_RECT mShadowScissor = {};
    std::array<XMFLOAT4X4, kCascadeCount> mCascadeLightViewProj = {};
    XMFLOAT4 mCascadeSplits = {};

    std::array<ComPtr<ID3D12Resource>, 2> mParticleBuffers;
    std::array<ComPtr<ID3D12Resource>, 2> mParticleCounters;
    ComPtr<ID3D12Resource> mParticleInitialUpload;
    ComPtr<ID3D12Resource> mParticleCounterUpload;
    ComPtr<ID3D12Resource> mParticleComputeConstantBuffer;
    ComPtr<ID3D12Resource> mParticleRenderConstantBuffer;
    BYTE* mParticleComputeCbMappedData = nullptr;
    BYTE* mParticleRenderCbMappedData = nullptr;
    UINT mParticleCurrentBuffer = 0;

    std::vector<D3D12_INPUT_ELEMENT_DESC> mInputLayout;
    std::vector<D3D12_INPUT_ELEMENT_DESC> mInstancedInputLayout;
    GBuffer mGBuffer;
    RenderingSystem mRenderingSystem;
    TemporalAA mTemporalAA;
    bool mTaaEnabled = true;
    bool mTaaClamp = true;
    bool mTaaReprojection = true;
    bool mShowMotionVectors = false;
    bool mDemoMoving = false;
    bool mResetTemporal = true;
    UINT mTaaFrame = 0;
    XMFLOAT4X4 mPreviousViewProj = {}, mCurrentViewProj = {};
    XMFLOAT3 mPreviousCameraRight = {}, mPreviousCameraUp = {};
    CBFrameLights mLights = {};
    std::vector<ShotLight> mShotLights;
    int mNextShotColor = 0;

    // Флаг wireframe режима - переключается кнопкой F
    bool mWireframe = false;
    bool mFrustumCullingEnabled = true;
    bool mOctreeCullingEnabled = true;
    bool mParticlesEnabled = true;
    bool mGammaCorrectionEnabled = true;
    bool mVignetteEnabled = true;
    bool mMarkedShadowTextureEnabled = true;
    // Independent top-down observer. Only the main camera determines the visible instance list.
    bool mObserverVisible = true;
    float mObserverHalfExtent = 5500.f;
    D3D12_VIEWPORT mObserverViewport = {};
    D3D12_RECT mObserverScissor = {};
    ComPtr<ID3D12Resource> mObserverAllInstances;
    D3D12_VERTEX_BUFFER_VIEW mObserverAllInstancesView = {};
    ComPtr<ID3D12Resource> mObserverLines;
    BYTE* mObserverLinesMapped = nullptr;
    D3D12_VERTEX_BUFFER_VIEW mObserverLinesView = {};
    XMFLOAT4X4 mObserverViewProj = {};

    // Камера
    float    mYaw = 0.f;
    float    mPitch = -0.1f;
    float    mRadius = 1000.f;
    XMFLOAT3 mEyePos = { 0.f, 200.f, -1000.f };
    XMFLOAT3 mCameraTarget = { 0.f, 100.f, 0.f };
    float    mCameraSpeed = 650.f;

    // Мышь: ЛКМ стреляет, ПКМ вращает камеру.
    bool  mMouseDown = false;
    POINT mLastMouse = {};
    float mMouseSens = 0.005f;
    float mZoomSpeed = 50.f;

    // UV
    XMFLOAT2 mUVScale = { 2.f, 2.f };
    XMFLOAT2 mUVOffset = { 0.f, 0.f };
    float    mUVScrollSpeed = 0.05f;

    XMFLOAT4X4 mProj = {};
};
