# Week 10+: Decal (Projection Decal, Broad/Narrow Culling, OBBTree)

## 1. 발제 목표 요약
- Forward Rendering 환경에서 +X Forward 축 기준 **Projection Decal** 패스와 `UDecalComponent` / `ADecalActor`를 구현합니다.
- **Decal Fade In / Out** 수명 주기와 `bReceivesDecals` 리시버 필터링, ShowFlag, Decal Stat을 구현합니다.
- 투영 대상 정적 메시를 효율적으로 선별하기 위해 **BVH, Broad Phase(AABB), Narrow Phase(OBB vs AABB, SAT), 메시 단위 `OBBTree` 가지치기(Pruning)**를 적용합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    Comp["UDecalComponent<br/>(Ortho / Perspective + Fade State Machine)"] --> Scene["FScene::Decals"]
    Scene -->|"Sort by SortOrder"| Pass["RenderGraph 'Decal' Pass"]
    BVH["Scene.BVH.Query(DecalAABB)"] --> Broad["Broad Phase (AABB Overlap)"]
    Broad --> Narrow["Narrow Phase (IntersectOBBAABB via SAT)"]
    Narrow --> OBBTree["MeshData.OBBTree->Intersects(DecalOBB)"]
    OBBTree -->|"bReceivesDecals = true"| Draw["Re-render Receiver Geometry<br/>(DecalShader.hlsl: ReadOnly Depth + Alpha/Additive Blend)"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `UDecalComponent` & Fade In/Out 상태 머신
- **컴포넌트 및 액터**: [`DecalComponent.h`](../../Source/Runtime/Components/DecalComponent.h)의 `UDecalComponent`와 [`DecalActor.h`](../../Source/Runtime/GameFramework/Actor/DecalActor.h)의 `ADecalActor`가 데칼 볼륨(`Extent`)과 머티리얼/텍스처를 관리합니다.
- **투영 모드**: 기본 직교(Orthographic) 데칼 볼륨뿐 아니라 `bPerspective` 옵션과 `SetDecalViewProj`를 통해 원근 투영(예: 프로젝터·페이크 스포트라이트)도 지원합니다.
- **페이드 상태 머신**: `Delay` → `FadeIn` → `Visible` → `FadeOut` 단계로 동작하며 `FMath::CubicInterp` 곡선으로 `Fade` 알파 계수를 계산합니다. `bAdditive` 플래그에 따라 `EPSOType::Decal`(AlphaBlend) 또는 `DecalAdditive`(Additive) PSO를 선택합니다.

### 3.2 다단계 공간 컬링 (`BVH` → `SAT` → `FOBBTree`)
- Forward 렌더링에서 데칼은 리시버 지오메트리를 재드로우해 투영하므로 불필요한 메시를 줄이는 것이 핵심입니다([`SceneRenderer.cpp`](../../Source/Runtime/Render/SceneRenderer.cpp) `"Decal"` 패스):
  1. `bReceivesDecals` 플래그가 켜진 불투명 리시버 배치만 대상으로 필터링합니다.
  2. `bDecalBVHCulling` 활성화 시 `Scene.BVH.Query`로 씬 전체에서 데칼 볼륨 후보를 빠르게 추출합니다.
  3. **Broad Phase**: 데칼 월드 AABB와 프리미티브 바운드를 교차 판정합니다.
  4. **Narrow Phase**: [`Frustum.h`](../../Source/Runtime/Math/Frustum.h)의 `IntersectOBBAABB`가 분리축 정리(SAT)로 회전된 데칼 OBB와 리시버 바운드를 정밀 검사합니다.
  5. **Mesh-Level Pruning (`FOBBTree`)**: [`OBBTree.h`](../../Source/Runtime/Math/OBBTree.h)의 `FOBBTree`가 정적 메시 내부 삼각형들을 계층적 OBB 트리로 보관하며, 데칼 OBB가 메시 바운드의 일부만 스쳐도 실제 삼각형과 겹치지 않으면 드로우를 생략합니다.

### 3.3 투영 셰이더 (`DecalShader.hlsl`)
- [`DecalShader.hlsl`](../../EngineResources/Shaders/DecalShader.hlsl)은 `DepthStencilState::ReadOnly`(`LESS_EQUAL`, Depth Write Off) 상태로 리시버 정점을 다시 변환하면서, `WorldPosition`에 `DecalVP`([`DecalData.h`](../../Source/Runtime/Render/DecalData.h))를 곱합니다.
- NDC 좌표가 `[-1, 1] × [-1, 1] × [0, 1]` 범위를 벗어나면 즉시 `discard`하고, 범위 내 좌표를 `[0, 1]` UV로 변환해 `Clamp` 샘플러로 데칼 텍스처를 샘플링한 뒤 `Fade`를 곱해 `LightingHDR` 타겟에 합성합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **단일 직교 데칼 → 직교/원근 겸용 + `DecalAdditive` PSO + HDR 패스 편입**: 초기 AlphaBlend 전용 데칼 패스가 가산 블렌딩(`DecalAdditive`)과 원근 투영을 지원하도록 확장되었고, `RenderGraph`의 `ForwardOpaque` 직후·`HeightFog` 이전에 배치되어 데칼이 안개와 톤매핑의 영향을 자연스럽게 받도록 개선되었습니다.
- **데칼 통계 연동**: `EStatFlags::Decal`을 통해 데칼 개수, 컬링 전후 리시버 수, 소요 시간을 실시간 모니터링할 수 있습니다.

---

## 5. 관련 소스 경로
- [`DecalComponent.h`](../../Source/Runtime/Components/DecalComponent.h), [`DecalActor.h`](../../Source/Runtime/GameFramework/Actor/DecalActor.h) — 데칼 컴포넌트(페이드, 투영 설정) 및 액터
- [`DecalData.h`](../../Source/Runtime/Render/DecalData.h), [`DecalShader.hlsl`](../../EngineResources/Shaders/DecalShader.hlsl) — 데칼 상수 데이터 및 투영 셰이더
- [`OBBTree.h`](../../Source/Runtime/Math/OBBTree.h), [`Frustum.h`](../../Source/Runtime/Math/Frustum.h) — `FOBBTree` 및 SAT `IntersectOBBAABB` 컬링
- [`SceneRenderer.cpp`](../../Source/Runtime/Render/SceneRenderer.cpp) — `"Decal"` RenderGraph 패스 및 4단계 컬링 로직

---
[← 이전 주차: Week 10](./week10-skeletal-skinning.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 11 →](./week11-animation.md)
