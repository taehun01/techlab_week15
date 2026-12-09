# Week 7: Let There Be Light (Forward Shading, Uber Shader, Tile Light Culling)

## 1. 발제 목표 요약
- Forward Shading 파이프라인에서 **Ambient, Directional, Point, Spot Light** 컴포넌트 및 에디터 와이어프레임 기즈모를 구현합니다.
- 하나의 셰이더 파일(`UberLit.hlsl`)에서 전처리기 매크로 분기로 **Gouraud, Lambert, Blinn-Phong, Unlit** 모델과 **Normal Mapping**, **World Normal ViewMode**를 통합 처리합니다.
- **Tile-based Light Culling**을 구현해 다수 광원 환경에서의 셰이딩 비용을 절감합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    Lights["Light Components<br/>(Directional, Point, Spot, Ambient)"] --> SceneData["FSceneRenderData::Commit()<br/>(SceneLights StructuredBuffer t8)"]
    Depth["DepthPrepass (SceneDepth)"] --> TileCS["TileLightCulling Compute Pass<br/>(32x32 Tiles, 64 Threads/Group)"]
    SceneData --> TileCS
    TileCS -->|"TileLightRanges (t9)<br/>PointIndices (t10), SpotIndices (t12)"| Forward["ForwardOpaque Pass<br/>(UberLit.hlsl)"]
    ShadowMask["ScreenShadowMask (t13)"] --> Forward
    SceneData --> Forward
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 라이트 컴포넌트 계층과 씬 프록시
- **컴포넌트 계층**: [`LightComponentBase.h`](../../Source/Runtime/Components/LightComponentBase.h) → [`LightComponent.h`](../../Source/Runtime/Components/LightComponent.h) 아래 [`AmbientLightComponent.h`](../../Source/Runtime/Components/AmbientLightComponent.h), [`DirectionalLightComponent.h`](../../Source/Runtime/Components/DirectionalLightComponent.h), [`LocalLightComponent.h`](../../Source/Runtime/Components/LocalLightComponent.h) → [`PointLightComponent.h`](../../Source/Runtime/Components/PointLightComponent.h) / [`SpotLightComponent.h`](../../Source/Runtime/Components/SpotLightComponent.h)로 구성됩니다.
- **GPU 패킹**: [`LightSceneProxy.h`](../../Source/Runtime/Engine/LightSceneProxy.h)와 [`SceneRenderData.h`](../../Source/Runtime/Render/SceneRenderData.h)가 가시 광원들을 `(Point → Spot → Directional)` 순으로 정렬해 단일 `FStructuredBuffer`(`SceneLights`, 슬롯 `t8`)에 업로드하고, 오프셋·카운트를 `FForwardLightingConstants`(`b1`)로 전달합니다.

### 3.2 `UberLit.hlsl` 우버 셰이더 & 노멀 매핑
- **전처리기 조합 컴파일**: [`RenderResourceManager.cpp`](../../Source/Runtime/Render/RenderResourceManager.cpp)가 [`UberLit.hlsl`](../../EngineResources/Shaders/UberLit.hlsl)을 `LIGHTING_MODEL_GOURAUD`, `LIGHTING_MODEL_LAMBERT`, `LIGHTING_MODEL_PHONG`, `LIGHTING_MODEL_UNLIT`, `VIEW_MODE_WORLD_NORMAL` 매크로와 `EVertexFactoryType`·`EMaterialRenderStyle` 조합별로 사전 컴파일합니다.
- **조명 연산 ([`LightEvaluation.hlsli`](../../EngineResources/Shaders/LightEvaluation.hlsli))**:
  - `Gouraud`: `Uber_VS`에서 정점 단위 라이팅 계산.
  - `Lambert` / `Phong`: `Uber_PS`에서 `CalculateTiledLighting` 호출(`Phong`은 하프 벡터 $H = \text{normalize}(L + V)$ 기반 Blinn-Phong 스페큘러 포함).
  - `Unlit`: 라이팅을 생략하며 `Emissive.w > 0.5`일 때 ACES 역 톤매핑(`bInverseToneMap`)을 지원합니다.
- **탄젠트 공간 노멀 매핑**: 표준 RGB 노멀맵뿐 아니라 `BC5_UNORM` / `BC5_SNORM` 2채널 노멀맵(`SurfaceParams.w`)과 Y축 반전(`SurfaceParams.x`)을 지원합니다.

### 3.3 Compute Shader 기반 Tile Light Culling (`32×32`)
- **타일 디스패치**: [`ForwardLightTiles.h`](../../Source/Runtime/Render/ForwardLightTiles.h)가 화면을 `32×32` 픽셀 타일(`LightTileSize = 32`)로 분할하고, [`TileBasedLightCulling.hlsl`](../../EngineResources/Shaders/TileBasedLightCulling.hlsl)(`[numthreads(64, 1, 1)]`)을 디스패치합니다.
- **타일 프러스텀 + 깊이 AABB 컬링**: 각 스레드그룹이 `SceneDepth`를 축소해 타일 최소/최대 깊이를 구하고 4개의 뷰 공간 타일 측면 평면(`BuildTileSidePlanes`) 및 타일 AABB(`BuildCellAABB`)를 구성한 뒤, Point Light 구체(`SphereInTile` + `SphereIntersectsAABB`)와 Spot Light 원뿔(`GetCullSphere` + Bart Wronski `SphereOutsideCone`)을 판정합니다.
- **공유 리스트 & 폴백**: `groupshared` 배열과 `InterlockedCompareExchange`로 `TileLightRanges`(`t9`), `TilePointIndices`(`t10`), `TileSpotIndices`(`t12`)를 기록하며, 타일당 상한(`MAX_LIGHTS_PER_CELL = 256`) 또는 풀 용량을 초과하면 `INVALID_LIGHT_LIST`로 마킹해 `UberLit.hlsl`이 안전하게 전체 순회로 폴백합니다.
- **디버그 시각화**: `EViewportMode::LightCulling` 및 [`LightCullingDebug.hlsl`](../../EngineResources/Shaders/LightCullingDebug.hlsl)로 타일별 활성 광원 밀도를 히트맵 오버레이로 검증합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **고정 크기 `cbuffer` 배열 → `StructuredBuffer` + DepthPrepass + Compute Culling**: 발제 당시 `NUM_POINT_LIGHT 4` 고정 배열에서 `SceneLights` `StructuredBuffer`(`t8`)와 `DepthPrepass` 선행 + Compute Shader 타일 컬링(Forward+) 파이프라인으로 확장되어 수십~수백 개 광원을 확장성 있게 처리합니다.
- **멀티 타겟 출력 확장**: `UberLit.hlsl`은 `SV_Target0`(Lit Color)과 함께 `SV_Target1`(`MaterialOutlineMask`)을 동시 출력하고, Week 15의 프로즌 포토 라이팅(`FrozenPhotoShadowMap`, `t2`)까지 통합 수용합니다.

---

## 5. 관련 소스 경로
- [`LightComponentBase.h`](../../Source/Runtime/Components/LightComponentBase.h), [`PointLightComponent.h`](../../Source/Runtime/Components/PointLightComponent.h), [`SpotLightComponent.h`](../../Source/Runtime/Components/SpotLightComponent.h) — 광원 컴포넌트 계층
- [`LightSceneProxy.h`](../../Source/Runtime/Engine/LightSceneProxy.h), [`SceneLightResources.h`](../../Source/Runtime/Render/SceneLightResources.h) — 광원 프록시 및 GPU 버퍼 패킹
- [`ForwardLightTiles.h`](../../Source/Runtime/Render/ForwardLightTiles.h), [`TileBasedLightCulling.hlsl`](../../EngineResources/Shaders/TileBasedLightCulling.hlsl) — 32×32 타일 라이트 컬링 CS
- [`UberLit.hlsl`](../../EngineResources/Shaders/UberLit.hlsl), [`LightEvaluation.hlsli`](../../EngineResources/Shaders/LightEvaluation.hlsli), [`LightData.hlsli`](../../EngineResources/Shaders/LightData.hlsli) — 우버 셰이더 및 조명 계산
- [`LightCullingDebug.hlsl`](../../EngineResources/Shaders/LightCullingDebug.hlsl) — 타일 라이트 밀도 디버그 셰이더

---
[← 이전 주차: Week 6+](./week06p-clearing-the-fog.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 8 →](./week08-shadow.md)
