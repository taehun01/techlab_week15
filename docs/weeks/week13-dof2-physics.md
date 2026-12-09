# Week 13: DOF2 (PhysX 강체/래그돌/차량, NvCloth, PhysicsAssetEditor & Depth of Field)

## 1. 발제 목표 요약
- **2가지 DOF**(**Degrees of Freedom & Depth of Field**)를 중심으로 물리 시뮬레이션과 카메라 심도 표현을 동시에 구축합니다.
- **PhysX 4.1.2 SDK**를 엔진에 통합해 강체(`FBodyInstance`), 충돌 셰이프(`UBodySetup`), 물리 머티리얼(`UPhysicalMaterial`), **`PxD6Joint` 제약(`FConstraintInstance`)**, **Ragdoll**, **차량(`PxVehicle`)**, **Physics Asset Editor**를 구현합니다.
- 선택 학습인 **NvCloth 천 시뮬레이션**과 후처리 **Depth of Field**(**DOF**)를 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart TD
    subgraph Physics["PhysX 4.1.2 & NvCloth"]
        Sys["FPhysicsSystem & FClothSystem"]
        Scene["FPhysScene (Fixed 1/60s Substep)<br/>& FClothScene (CPU / DX11)"]
        Body["FBodyInstance (Static / Kinematic / Simulated)<br/>& FConstraintInstance (PxD6Joint)"]
        Vehicle["FPhysXVehicleManager (PxVehicleUpdates)"]
        Asset["UPhysicsAsset & UBodySetup<br/>(Triangle/Convex/HeightField Cook)"]
    end
    subgraph DOF["Depth of Field Post-Process (HDR)"]
        Prep["FDOFRenderer::Prepare (Thin-Lens CoC)"]
        FG["DOF_Foreground (Half-Res)"]
        BG["DOF_Background (Half-Res)"]
        Fin["DOF_Finalize (SceneColor + FG + BG)"]
        Prep --> FG --> Fin
        Prep --> BG --> Fin
    end

    Sys --> Scene
    Asset --> Body
    Scene --> Body
    Scene --> Vehicle
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 PhysX 4.1.2 통합, 강체·충돌 필터 & `PxD6Joint` 래그돌
- **SDK 및 씬 관리**: [`PhysicsSystem.h`](../../Source/Runtime/Physics/PhysicsSystem.h)가 전역 `PxFoundation`·`PxPhysics`·`PxVehicleSDK`(+Z Up, +X Forward)를 초기화하고, [`PhysScene.h`](../../Source/Runtime/Physics/PhysScene.h)의 `FPhysScene`이 `UWorld`마다 `1/60s` 고정 타임스텝(최대 120 서브스텝) 시뮬레이션과 `FSimulationEventCallback`(`onContact`, `onWake`, `onSleep`, `onConstraintBreak`)·`FSimulationFilterCallback`(다중 바디 자기 충돌 테이블 질의)을 수행합니다.
- **에셋 콜리전 & 쿠킹**: [`BodySetup.h`](../../Source/Runtime/Physics/BodySetup.h)가 `FKAggregateGeom`(Sphere, Box, Sphyl/Capsule, Convex)과 `PxTriangleMesh` / `PxConvexMesh`(디스크 `.pxconvex` 캐시) / `PxHeightField` 쿠킹을 담당합니다.
- **강체 & 조인트 래퍼**: [`BodyInstance.h`](../../Source/Runtime/Physics/BodyInstance.h)의 `FBodyInstance`가 `PxRigidActor`를 래핑하며(`Static`/`Kinematic`/`Simulated`), [`ConstraintInstance.h`](../../Source/Runtime/Physics/ConstraintInstance.h)의 `FConstraintInstance`가 `PxD6Joint`의 Linear/Cone/Twist 제한과 SLERP 드라이브를 캡슐화합니다. [`PhysicsAsset.h`](../../Source/Runtime/Physics/PhysicsAsset.h)의 `UPhysicsAsset`이 본별 `USkeletalBodySetup`과 `UPhysicsConstraintTemplate`, 자기 충돌 비활성 테이블을 묶어 래그돌을 구성합니다.
- **차량 시뮬레이션**: [`PhysXVehicleManager.h`](../../Source/Runtime/Physics/PhysXVehicleManager.h), [`WheeledVehicleMovementComponent.h`](../../Source/Runtime/Components/WheeledVehicleMovementComponent.h), [`Rover.h`](../../Source/Gameplay/Vehicle/Rover.h)가 서스펜션 레이캐스트와 타이어 마찰 테이블(`UPhysicalMaterial::TireFrictionScale`) 기반 차량 주행을 구현합니다.

### 3.2 `NvCloth` 천 시뮬레이션 & 전용 에디터
- **NvCloth 백엔드**: [`ClothScene.h`](../../Source/Runtime/Physics/Cloth/ClothScene.h)와 [`ClothingAsset.h`](../../Source/Runtime/Physics/Cloth/ClothingAsset.h)가 CPU 및 DX11 팩토리를 지원하며 `PhaseConfig`(Vertical/Horizontal/Bending/Shearing 강성), 가상 파티클([`ClothVirtualParticles.h`](../../Source/Runtime/Physics/Cloth/ClothVirtualParticles.h)), 그리고 `UPhysicsAsset` 및 주변 월드 강체로부터 추출한 구체/평면 충돌체([`ClothCollision.h`](../../Source/Runtime/Physics/Cloth/ClothCollision.h))를 시뮬레이션합니다.
- **에디터 도구**: [`PhysicsAssetEditor.h`](../../Source/Editor/PhysicsAssetEditor/PhysicsAssetEditor.h)(본/프리미티브/조인트 기즈모 편집, 실시간 래그돌 시뮬레이션 및 Ctrl+우클릭 `PxD6Joint` 마우스 그랩), [`PhysicalMaterialEditor.h`](../../Source/Editor/PhysicalMaterialEditor/PhysicalMaterialEditor.h), 그리고 `SkeletalMeshEditor` 내 `FClothPaintTool`을 제공합니다.

### 3.3 물리 기반 박막 렌즈 Depth of Field (DOF)
- **CoC 계산**: [`DOFRenderer.h`](../../Source/Runtime/Render/PostProcess/DOFRenderer.h)의 `FDOFRenderer::Prepare`가 센서 크기, 초점 거리, F-Stop(`FocalDistance`), 조리개 날 수(`BladeCount` 4~16) 및 보케 원형도(`BokehRoundness`)를 바탕으로 픽셀당 착란원(Circle of Confusion) 반경을 계산합니다.
- **3-Pass HDR 파이프라인**: `ToneMap` 이전 HDR 단계에서 Half-Resolution(`Width/2 × Height/2`, `R16G16B16A16_Float`)으로 [`DOF_Foreground.hlsl`](../../EngineResources/Shaders/DOF_Foreground.hlsl)(음수 CoC 전경 블러 + 커버리지 알파)과 [`DOF_Background.hlsl`](../../EngineResources/Shaders/DOF_Background.hlsl)(양수 CoC 배경 블러)을 생성한 뒤, [`DOF_Finalize.hlsl`](../../EngineResources/Shaders/DOF_Finalize.hlsl)에서 풀 해상도 씬과 합성합니다. [`DOFVisualize.hlsl`](../../EngineResources/Shaders/DOFVisualize.hlsl)로 전경(파랑)·초점(초록)·배경(빨강) CoC를 디버깅할 수 있습니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **단순 `focusDepth / focusRange` 블러 → 3-Pass 다각형 보케 물리 DOF + 자동 노출 연동**: 초기 단순 선형 블러에서 전경/배경 분리 다중 링 샘플링, 다각형 조리개 보케, 그리고 [`ExposureMeterRenderer.h`](../../Source/Runtime/Render/PostProcess/ExposureMeterRenderer.h)(F-Stop·셔터·ISO 기반 Sunny16 노출)와 일관된 물리 카메라 모델로 확장되었습니다.
- **PhysX 자동 설치 & 캐시**: [`Setup/Build/InstallPhysX.ps1`](../../Setup/Build/InstallPhysX.ps1)로 지정 커밋의 PhysX 4.1.2 빌드를 자동화하고, Convex 메시 쿠킹 결과를 디스크에 캐싱(`CookedConvexData`)해 로딩 속도를 개선했습니다.

---

## 5. 관련 소스 경로
- [`PhysicsSystem.h`](../../Source/Runtime/Physics/PhysicsSystem.h), [`PhysScene.h`](../../Source/Runtime/Physics/PhysScene.h) — PhysX 4.1.2 SDK 및 고정 스텝 씬 관리
- [`BodySetup.h`](../../Source/Runtime/Physics/BodySetup.h), [`BodyInstance.h`](../../Source/Runtime/Physics/BodyInstance.h), [`ConstraintInstance.h`](../../Source/Runtime/Physics/ConstraintInstance.h) — 콜리전 쿠킹, 강체 및 `PxD6Joint` 래퍼
- [`PhysicsAsset.h`](../../Source/Runtime/Physics/PhysicsAsset.h), [`PhysXVehicleManager.h`](../../Source/Runtime/Physics/PhysXVehicleManager.h) — 래그돌 에셋 및 차량 물리 매니저
- [`ClothScene.h`](../../Source/Runtime/Physics/Cloth/ClothScene.h), [`ClothingAsset.h`](../../Source/Runtime/Physics/Cloth/ClothingAsset.h) — NvCloth 천 시뮬레이션 시스템
- [`PhysicsAssetEditor.h`](../../Source/Editor/PhysicsAssetEditor/PhysicsAssetEditor.h), [`PhysicalMaterialEditor.h`](../../Source/Editor/PhysicalMaterialEditor/PhysicalMaterialEditor.h) — 피직스 에셋·재질 에디터
- [`DOFRenderer.h`](../../Source/Runtime/Render/PostProcess/DOFRenderer.h), [`DOF_Foreground.hlsl`](../../EngineResources/Shaders/DOF_Foreground.hlsl), [`DOF_Background.hlsl`](../../EngineResources/Shaders/DOF_Background.hlsl), [`DOF_Finalize.hlsl`](../../EngineResources/Shaders/DOF_Finalize.hlsl) — 3-Pass HDR DOF 렌더러 및 셰이더

---
[← 이전 주차: Week 12](./week12-particles.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 14 →](./week14-terrain-and-navigation.md)
