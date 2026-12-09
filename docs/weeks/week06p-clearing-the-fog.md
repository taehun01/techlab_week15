# Week 6+: Clearing the Fog (멀티패스 후처리, Height Fog, RenderGraph)

## 1. 발제 목표 요약
- Pixel Shader와 **멀티패스 후처리(Post-Process) 렌더링** 구조를 이해하고 구현합니다.
- **ViewMode Scene Depth** 가시화, **`UExponentialHeightFogComponent`(Exponential Height Fog & Basic Inscattering)**, ShowFlag 제어, 풀스크린 쿼드/삼각형 기반 깊이 복원을 구현합니다.
- 선택 학습 요소로 `URotatingMovementComponent`, `UProjectileMovementComponent`, **FXAA** 안티앨리어싱을 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

현재 엔진의 모든 멀티패스 렌더링과 핑퐁 타겟 전환은 [`FRenderGraphBuilder`](../../Source/Runtime/Render/RenderGraph/RenderGraph.h)와 [`FSceneViewTargets`](../../Source/Runtime/Render/SceneViewTargets.h)가 일관되게 조율합니다.

```mermaid
flowchart LR
    SceneColor["SceneColorFront / Back (Ping-Pong)<br/>& LightingHDR (R16G16B16A16_Float)"]
    SceneDepth["SceneDepth (R24G8_Typeless DSV+SRV)"]
    RG["FRenderGraphBuilder::Execute()<br/>(GTexturePool + UnbindConflictingViews)"]

    SceneDepth --> FogPass["HeightFog Pass<br/>(HeightFogShader.hlsl)"]
    LightingHDR["LightingHDR"] --> FogPass
    FogPass -->|"After Fog"| Trans["Translucent Pass<br/>(FogTransmittance b3)"]
    SceneDepth --> DepthViz["SceneDepthVisualization<br/>(SceneDepthShader.hlsl)"]
    LDR["ToneMapped LDR"] --> FXAA["FXAA Pass (FxaaShader.hlsl)"]
    RG -.->|"Manages"| FogPass
    RG -.->|"Manages"| DepthViz
    RG -.->|"Manages"| FXAA
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `FRenderGraphBuilder` & 핑퐁 렌더 타겟
- **리소스 해저드 방지**: [`RenderGraph.cpp`](../../Source/Runtime/Render/RenderGraph/RenderGraph.cpp)의 `FRenderGraphBuilder::Execute`는 매 패스 실행 직전 `UnbindConflictingViews()`를 호출해 현재 패스가 쓸 RTV/DSV/UAV와 겹치는 이전 패스의 SRV 바인딩을 자동 해제합니다.
- **임시 텍스처 풀링**: 패스 간 중간 타겟은 `CreateTexture`로 요청해 정적 `GTexturePool`에서 재사용하며 `~FRenderGraphBuilder` 소멸 시 반납합니다.
- **핑퐁 컬러 버퍼**: [`SceneViewTargets.h`](../../Source/Runtime/Render/SceneViewTargets.h)의 `FSceneViewTargets`는 `SceneColors[2]`(`Front`/`Back`)와 `R24G8_Typeless` 깊이 버퍼(DSV + SRV 겸용)를 유지해 `FXAA`, `PhotoFilter`, `RewindVhs` 등의 LDR 후처리 패스가 `SwapSceneColor()`로 교차 입출력합니다.

### 3.2 Exponential Height Fog 및 반투명 안개 통합
- **컴포넌트 및 액터**: [`ExponentialHeightFogComponent.h`](../../Source/Runtime/Components/ExponentialHeightFogComponent.h)의 `UExponentialHeightFogComponent`가 `FogDensity`, `FogHeightFalloff`, `FogHeight`(`WorldLocation.Z`), `FogColor`, `StartDistance`, `FogMaxOpacity`, `FogCutoffDistance`를 노출하며 [`ExponentialHeightFogActor.h`](../../Source/Runtime/GameFramework/Actor/ExponentialHeightFogActor.h)로 씬에 배치됩니다.
- **깊이 기반 해석적 적분 (`HeightFogShader.hlsl`)**: [`HeightFogRenderer.h`](../../Source/Runtime/Render/PostProcess/HeightFogRenderer.h)가 실행하는 [`HeightFogShader.hlsl`](../../EngineResources/Shaders/HeightFogShader.hlsl)은 `SceneDepth`를 `InverseViewProjection`으로 월드 좌표로 복원한 뒤, `StartDistance`부터 히트 지점까지 지수 높이 분포의 선적분을 로그-합(`LogTau`) 및 테일러 근사(`1 - A/2 + A^2/6`)로 안정적으로 계산해 HDR 버퍼에 알파 블렌딩합니다.
- **반투명 메쉬 안개 연동**: 불투명 오브젝트 뒤로 그려지는 `Translucent` 패스([`StaticMeshTranslucentShader.hlsl`](../../EngineResources/Shaders/StaticMeshTranslucentShader.hlsl))는 별도로 `TranslucentFogConstants` (`b3`)를 바인딩해 안개 투과율(`FogTransmittance`)을 픽셀 단위로 적용합니다.

### 3.3 Scene Depth 시각화, FXAA & 이동 컴포넌트
- **Scene Depth ViewMode**: [`SceneDepthRenderer.h`](../../Source/Editor/Rendering/SceneDepthRenderer.h)와 [`SceneDepthShader.hlsl`](../../EngineResources/Shaders/SceneDepthShader.hlsl)이 깊이 버퍼를 선형화해 뷰포트에 가시화합니다.
- **FXAA (Post-ToneMap)**: [`FXAARenderer.h`](../../Source/Runtime/Render/PostProcess/FXAARenderer.h)가 [`FxaaShader.hlsl`](../../EngineResources/Shaders/FxaaShader.hlsl)(UE Quality 4 / FXAA 프리셋 29: 12스텝 에지 탐색 + 서브픽셀 블렌드)로 톤매핑 이후 LDR 버퍼의 계단 현상을 제거합니다.
- **이동 컴포넌트 (선택 학습 구현)**: [`RotatingMovementComponent.h`](../../Source/Runtime/Components/RotatingMovementComponent.h)와 [`ProjectileMovementComponent.h`](../../Source/Runtime/Components/ProjectileMovementComponent.h)가 각각 `UMovementComponent`를 상속해 엔진에 정식 편입되었습니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **LDR 후처리 → HDR 선형 파이프라인 + RenderGraph**: 초기 `SceneColor` 직접 후처리에서 현재는 `LightingHDR`(`R16G16B16A16_Float`) 공간에서 `HeightFog` → `Translucent` → `DOF` → `LensFlare` → `ToneMap`(ACES)을 거친 뒤 LDR에서 `FXAA`·오버레이가 실행되도록 정교화되었습니다.
- **임시 효과 `FireBallComponent` → 범용 `PointLight` + `RenderGraph` 확장**: Week 6+에서 후처리 연습용으로 구현했던 `FireBallComponent`는 이후 Week 7의 정식 라이팅(`UPointLightComponent` / `TileLightCulling`) 시스템으로 통합·대체되었고, 포스트프로세스 프레임워크는 DOF, LensFlare, ExposureMeter, PhotoFilter, RewindVhs로 확장되었습니다.

---

## 5. 관련 소스 경로
- [`RenderGraph.h`](../../Source/Runtime/Render/RenderGraph/RenderGraph.h), [`RenderGraph.cpp`](../../Source/Runtime/Render/RenderGraph/RenderGraph.cpp) — 렌더 패스 그래프 및 리소스 해저드 관리
- [`SceneViewTargets.h`](../../Source/Runtime/Render/SceneViewTargets.h) — 핑퐁 `SceneColors` 및 `R24G8` 깊이 타겟
- [`ExponentialHeightFogComponent.h`](../../Source/Runtime/Components/ExponentialHeightFogComponent.h) — 지수 높이 안개 컴포넌트
- [`HeightFogRenderer.h`](../../Source/Runtime/Render/PostProcess/HeightFogRenderer.h), [`HeightFogShader.hlsl`](../../EngineResources/Shaders/HeightFogShader.hlsl) — Height Fog 렌더러 및 셰이더
- [`FXAARenderer.h`](../../Source/Runtime/Render/PostProcess/FXAARenderer.h), [`FxaaShader.hlsl`](../../EngineResources/Shaders/FxaaShader.hlsl) — FXAA 후처리 패스
- [`SceneDepthRenderer.h`](../../Source/Editor/Rendering/SceneDepthRenderer.h), [`SceneDepthShader.hlsl`](../../EngineResources/Shaders/SceneDepthShader.hlsl) — Scene Depth 뷰모드
- [`RotatingMovementComponent.h`](../../Source/Runtime/Components/RotatingMovementComponent.h), [`ProjectileMovementComponent.h`](../../Source/Runtime/Components/ProjectileMovementComponent.h) — 회전·발사체 이동 컴포넌트

---
[← 이전 주차: Week 6](./week06-editor-and-pie.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 7 →](./week07-lighting.md)
