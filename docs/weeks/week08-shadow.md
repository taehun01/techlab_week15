# Week 8: Where there is light, there is also shadow (Shadow Atlas, CSM, PCF/PCSS)

## 1. 발제 목표 요약
- Directional(Orthographic), Spot(Perspective), Point(6면) 광원의 **Shadow Map**을 구현하고 다중 광원의 동시 그림자를 지원합니다.
- `bCastShadows` / `bReceiveShadow` 제어, **Shadow Acne / Peter Panning** 방지를 위한 Constant & Slope-Scaled Bias, **PCF(Percentage Closer Filtering)** 소프트 섀도우, Shadow Depth Map 뷰어 및 Stat을 구현합니다.
- 선택 심화 항목인 **Cascaded Shadow Map(CSM)**, **Shadow Atlas**, **PCSS(Percentage Closer Soft Shadows)**, 그림자 갱신 컬링을 탐구·구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

Kurisu Engine은 광원 종류와 무관하게 모든 그림자 맵을 하나의 4K `Texture2DArray` 아틀라스에 패킹하고, 별도의 Screen-Space Shadow Mask(`RGBA` 4채널)로 투영한 뒤 `UberLit`에서 샘플링합니다.

```mermaid
flowchart LR
    InitShadow["InitDynamicShadows & AllocateShadowDepthTargets<br/>(FQuadTree Packing into 4096x4096 Texture2DArray)"]
    DepthPass["ShadowDepths Pass<br/>(ShadowDepth.hlsl: PreShadowTranslation + Bias)"]
    ProjPass["ShadowProjection Pass<br/>(ShadowProjection.hlsl: PCF / PCSS -> 4ch Mask)"]
    LitPass["ForwardOpaque Pass<br/>(UberLit reads ScreenShadowMask t13)"]

    InitShadow --> DepthPass --> ProjPass --> LitPass
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 Shadow Atlas (`FQuadTree`) & 다중 광원 패킹
- **단일 `Texture2DArray` 아틀라스**: [`ShadowSetup.cpp`](../../Source/Runtime/Render/ShadowSetup.cpp)와 [`ShadowRendering.h`](../../Source/Runtime/Render/ShadowRendering.h)는 `4096×4096` 해상도·최대 8슬라이스(`MaxShadowAtlasSlices = 8`, 포맷 `R32_Typeless`)의 `ShadowDepthAtlas`를 사용합니다.
- **타일 할당**: `AllocateShadowDepthTargets()`가 그림자 맵을 큰 해상도 순으로 정렬한 뒤 `ShadowBorder = 4` 텍셀 여백을 포함해 [`FQuadTree`](../../Source/Runtime/Math/QuadTree.h)로 각 슬라이스에 사각 타일을 패킹합니다.
- **광원별 투영 방식 ([`LightSceneProxy.cpp`](../../Source/Runtime/Engine/LightSceneProxy.cpp))**:
  - **Directional Light (CSM)**: 최대 4개 캐스케이드(`MaxDynamicShadowCascades = 4`, 콘솔 명령 `CSM`으로 개수·로그 비율 조절 가능). `CascadeDistributionExponent`로 분할 거리를 계산하고, 카메라 절두체 분할 구(Sphere)를 계산해 텍셀 그리드에 스냅(`SetupWholeSceneProjection`)함으로써 카메라 이동 시 그림자 떨림(Shimmering)을 방지합니다. 캐스케이드 경계는 `CascadeTransitionFraction = 0.3f` 구간에서 `smoothstep`으로 블렌딩됩니다.
  - **Spot Light**: `2 * OuterConeAngle` FOV의 원근 Shadow Map 1장 생성.
  - **Point Light**: 하드웨어 큐브맵 대신 **6개의 90° 원근 Shadow Map**(`+X, -X, +Y, -Y, +Z, -Z`)을 생성해 화면 기여도 기반 적응형 해상도(`ComputeWholeSceneShadowResolution`: 최소 `32` ~ `FadeResolution 64`)로 아틀라스에 패킹합니다.

### 3.2 Shadow Depth & Screen-Space Projection (PCF / PCSS)
- **Shadow Depth Pass ([`ShadowDepth.hlsl`](../../EngineResources/Shaders/ShadowDepth.hlsl))**: `PreShadowTranslation`으로 부동소수점 정밀도를 확보하고, 원근 광원은 선형 깊이 `(Position.w - ShadowNear) / (MaxSubjectZ - MinSubjectZ)`, 직교 광원은 `max(z, 0.0f)` 클램프(근평면 뒤 캐스터 유지)를 적용합니다. PS에서는 `DepthBias + SlopeBias * Slope`를 적용해 `SV_Depth`를 출력하며 `Masked` 머티리얼은 `clip()`으로 알파 컷아웃 그림자를 생성합니다.
- **4채널 Screen Shadow Mask ([`ShadowProjection.hlsl`](../../EngineResources/Shaders/ShadowProjection.hlsl))**: `FinalizeShadowLights`가 바운딩 구가 겹치지 않는 광원들을 최대 4개 채널(R/G/B/A)에 분배합니다. 투영 패스에서는 `InterleavedGradientNoise`로 회전시킨 Poisson Disk 샘플링과 화면 공간 `ddx`/`ddy` 기반 리시버 슬로프 바이어스를 결합해 Acne와 Peter Panning을 동시에 억제합니다.
- **필터링 모드 (`EPcfMode`)**: `Off`(1탭 하드웨어 `SampleCmpLevelZero`), `Sample8` / `Sample16` / `Sample32`(Poisson PCF), 그리고 Directional/Spot 대상 **PCSS**(16탭 Blocker Search + `LightSourceSize` 기반 반음영 반경 계산 + QR 분해 이방성 `SurfaceKernel`)를 지원합니다.
- **캐스케이드 디버그 뷰**: [`CascadeFloorRenderer.h`](../../Source/Editor/Rendering/CascadeFloorRenderer.h)와 `CascadeFloorShader.hlsl`로 CSM 구간별 색상을 바닥에 가시화할 수 있습니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **광원별 개별 SRV 바인딩 → 통합 `ShadowDepthAtlas` + 4채널 `ScreenShadowMask`**: 발제 선택 학습이었던 Shadow Atlas와 CSM·PCSS가 기본 아키텍처로 통합되어, `UberLit.hlsl`은 다수의 Shadow Map을 직접 순회하는 대신 단일 `ScreenShadowMask`(`t13`)만 샘플링합니다.
- **프록시 단위 프러스텀/가시성 컬링**: `ShadowSetup.cpp`에서 뷰 프러스텀과 겹치지 않는 광원의 그림자 패스를 생략해 불필요한 드로우를 차단합니다.

---

## 5. 관련 소스 경로
- [`ShadowSetup.cpp`](../../Source/Runtime/Render/ShadowSetup.cpp), [`ShadowRendering.h`](../../Source/Runtime/Render/ShadowRendering.h) — QuadTree 아틀라스 패킹, CSM 분할 및 그림자 셋업
- [`LightSceneProxy.cpp`](../../Source/Runtime/Engine/LightSceneProxy.cpp) — Directional/Spot/Point 그림자 투영 초기화
- [`ShadowDepth.hlsl`](../../EngineResources/Shaders/ShadowDepth.hlsl), [`ShadowProjection.hlsl`](../../EngineResources/Shaders/ShadowProjection.hlsl) — 깊이 생성 및 PCF/PCSS 투영 셰이더
- [`ShadowPreview.hlsl`](../../EngineResources/Shaders/ShadowPreview.hlsl), [`CascadeFloorRenderer.h`](../../Source/Editor/Rendering/CascadeFloorRenderer.h) — 그림자 맵 미리보기 및 CSM 시각화

---
[← 이전 주차: Week 7](./week07-lighting.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 9 →](./week09-delegate-and-lua.md)
