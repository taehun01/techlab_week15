# Week 14: Walk This Way (Landscape 청크/LOD/스플래팅, PhysX HeightField & Recast/Detour)

## 1. 발제 목표 요약
- 16비트 하이트맵 기반 **청크(Chunk) 지형(`ALandscape`)**, 청크별 AABB 프러스텀 컬링, 거리 기반 **Geo-mipmapping LOD & 이웃 청크 크랙(Crack) 방지**, **4레이어 RGBA Splatting** 렌더링을 구현합니다.
- 지형 높이·노멀 CPU 질의, 마우스 피킹, **`PxHeightField` PhysX 충돌**을 구현해 캐릭터와 강체가 지형 위에서 경사 제한을 지키며 이동하게 합니다.
- **Recast/Detour**를 통합해 지형(LOD 0)과 정적 메시를 반영한 **NavMesh 빌드**, 경로 탐색, NavMesh/경로 오버레이, 캐릭터/AI 이동을 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    HeightPNG["16-bit Heightmap PNG / Procedural"] --> Land["ALandscape / ULandscapeComponent Chunks"]
    Land -->|"FLandscapeHeightmapResource (t16)<br/>+ 4-Neighbor LOD <= 1 Morph/Stitch"| Render["FLandscapeVertexFactory<br/>+ 4-Layer RGBA Splatting (b13)"]
    Land -->|"UBodySetup::CreateHeightField"| PhysX["PhysX PxHeightField Static Collider"]
    Land -->|"LOD 0 ExportNavigationGeometry"| NavBuild["UNavigationSystemV1::Build<br/>(Recast Heightfield -> PolyMesh -> dtNavMesh)"]
    StaticMesh["StaticMeshes (CanAffectNav)"] --> NavBuild
    NavBuild -->|"dtNavMeshQuery::findStraightPath"| Follow["UPathFollowingComponent & APlayerController::MoveToLocation"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 청크 지형, 4-이웃 LOD 제약 & 멀티레이어 스플래팅
- **청크 분할 & 공유 버퍼**: [`Landscape.h`](../../Source/Runtime/Landscape/Landscape.h)와 [`LandscapeComponent.h`](../../Source/Runtime/Landscape/LandscapeComponent.h)가 전체 지형을 최대 `1024`개의 `ULandscapeComponent` 청크로 분할합니다. [`LandscapeRender.h`](../../Source/Runtime/Landscape/LandscapeRender.h)의 `FLandscapeSharedBufferCache`가 서브섹션(`SubsectionSizeQuads`)과 Mip별 공용 정점/인덱스 버퍼를 공유합니다.
- **연속 LOD, 크랙 방지 & 모핑**: [`LandscapeComponentSceneProxy.h`](../../Source/Runtime/Landscape/LandscapeComponentSceneProxy.h)의 `BuildViewLODs`가 화면 크기 기반 LOD를 산출한 뒤, 4방향 이웃 청크 그래프에서 Dijkstra/우선순위 큐 패스를 돌려 인접 청크 간 LOD 차이가 항상 `<= 1`이 되도록 보정합니다. 셰이더에서는 `NeighborLODs[4]`(`b11`)를 이용해 경계 스티칭과 연속 지오메트리 모핑(`bMorphing`)을 수행해 크랙과 팝핑을 제거합니다.
- **하이트맵 팩킹 & 4레이어 스플래팅**: [`LandscapeHeightmap.h`](../../Source/Runtime/Landscape/LandscapeHeightmap.h)가 16비트 높이(`HeightHigh`, `HeightLow`)와 중앙차분 노멀(`NormalX`, `NormalY`)을 RGBA 4바이트 텍스처 배열(`t16`)로 팩킹합니다. [`LandscapeSplat.h`](../../Source/Runtime/Landscape/LandscapeSplat.h)와 [`LandscapeSplat.hlsli`](../../EngineResources/Shaders/LandscapeSplat.hlsli)가 `SplatMap`(`t17`) RGBA 가중치로 4개 레이어(`t18..21` Albedo, `t22..25` Normal)를 월드 타일링 UV와 분리해 블렌딩합니다.

### 3.2 `PxHeightField` 충돌, CPU 질의 & 에디터 패널
- **PhysX 충돌**: `ULandscapeComponent::GetBodySetup()`이 `FLandscapeHeightfieldData`를 [`BodySetup.cpp`](../../Source/Runtime/Physics/BodySetup.cpp)의 `CreateHeightField`로 전달해 `PxHeightFieldSample` 기반 `PxHeightField`를 생성하고 월드-정렬 정적 바디로 등록합니다.
- **CPU 높이/노멀/피킹**: [`LandscapeDataAccess.h`](../../Source/Runtime/Landscape/LandscapeDataAccess.h)와 [`LandscapePicking.h`](../../Source/Runtime/Landscape/LandscapePicking.h)가 `TryGetSurfaceAtWorldXY` 및 레이 피킹을 제공하고, [`LandscapeEditorPanel.h`](../../Source/Editor/Landscape/LandscapeEditorPanel.h)가 PNG 임포트, 절차적 지형 생성, 강제 LOD 프리뷰를 지원합니다.

### 3.3 Recast/Detour 내비게이션 & 경로 추적
- **멀티 에이전트 NavMesh 빌드**: [`NavigationSystem.h`](../../Source/Runtime/Navigation/NavigationSystem.h)의 `UNavigationSystemV1::Build`는 지형의 LOD 0 지오메트리(`ExportNavigationGeometry`)와 내비게이션 영향 정적 메시를 모아 Kurisu Z-Up 좌표를 Recast Y-Up `(X, Z, Y)`로 변환한 뒤, 등록된 [`FNavAgentProperties`](../../Source/Runtime/Navigation/NavigationTypes.h)(반지름, 높이, `MaxStepHeight`, `MaxSlope`)별로 [`FRecastNavMesh`](../../Source/Runtime/Navigation/RecastNavMesh.h)를 생성합니다.
- **자동 셀 크기 & 경로 질의**: `bAutoCellSize` 활성화 시 이진 탐색으로 그리드 상한(`4096`, 8비트 Distance Field 127셀 반경)을 만족하는 `EffectiveCellSize`를 찾고, `rcBuildPolyMesh` → `dtCreateNavMeshData`(`buildBvTree = true`)를 생성합니다. `FindPath`는 `dtNavMeshQuery`(`findNearestPoly` → `findPath` → `findStraightPath`)로 직선화된 웨이포인트를 반환합니다.
- **디버그 오버레이 & 이동 실행**: [`NavigationDebug.h`](../../Source/Runtime/Navigation/NavigationDebug.h)가 반투명 NavMesh 폴리곤과 벽 경계선을 렌더링하며, [`PathFollowingComponent.h`](../../Source/Runtime/Components/PathFollowingComponent.h)와 [`PlayerController.h`](../../Source/Runtime/GameFramework/PlayerController.h)의 `MoveToLocation`이 경로 추적을 수행합니다(Week 15 허브의 **가이드 고양이 `ACatActor`**와 Lua `LandscapeClick.lua` / `ClickToMove.lua`에서도 이 시스템을 그대로 사용합니다).

---

## 4. 초기 발제 대비 발전 및 변경점
- **정적 인덱스 교체 → 4-이웃 그래프 기반 LOD 제한 + 연속 모핑**: 이웃 청크 LOD 차이를 `<= 1`로 강제하는 그래프 패스와 서브섹션 미프 경계 복제(`BuildHeightmapMips`)가 추가되어 경계 틈과 LOD 전환 팝핑이 모두 제거되었습니다.
- **지속성 & 에이전트 일반화**: 빌드된 NavMesh 타일을 씬과 함께 저장·복원(`GetBuiltTileData`/`RestoreBuiltTileData`)할 수 있으며, `dtCrowd` 대신 경량의 `UPathFollowingComponent`로 플레이어 클릭 이동과 NPC 추종(`ACatActor`)을 통합 처리합니다.

---

## 5. 관련 소스 경로
- [`Landscape.h`](../../Source/Runtime/Landscape/Landscape.h), [`LandscapeComponent.h`](../../Source/Runtime/Landscape/LandscapeComponent.h) — 지형 액터 및 청크 컴포넌트
- [`LandscapeRender.h`](../../Source/Runtime/Landscape/LandscapeRender.h), [`LandscapeComponentSceneProxy.h`](../../Source/Runtime/Landscape/LandscapeComponentSceneProxy.h) — 공유 그리드 버퍼 및 4-이웃 LOD 제약
- [`LandscapeHeightmap.h`](../../Source/Runtime/Landscape/LandscapeHeightmap.h), [`LandscapeSplat.h`](../../Source/Runtime/Landscape/LandscapeSplat.h), [`LandscapeSplat.hlsli`](../../EngineResources/Shaders/LandscapeSplat.hlsli) — 하이트맵 패킹 및 4레이어 스플래팅
- [`LandscapeDataAccess.h`](../../Source/Runtime/Landscape/LandscapeDataAccess.h), [`LandscapeEditorPanel.h`](../../Source/Editor/Landscape/LandscapeEditorPanel.h) — 높이/노멀 질의, NavMesh 익스포트 및 에디터 패널
- [`NavigationSystem.h`](../../Source/Runtime/Navigation/NavigationSystem.h), [`RecastNavMesh.h`](../../Source/Runtime/Navigation/RecastNavMesh.h), [`NavigationDebug.h`](../../Source/Runtime/Navigation/NavigationDebug.h) — Recast/Detour 빌드, 경로 질의 및 오버레이
- [`PathFollowingComponent.h`](../../Source/Runtime/Components/PathFollowingComponent.h) — 경로 추종 컴포넌트

---
[← 이전 주차: Week 13](./week13-dof2-physics.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 15 →](./week15-junglefinder.md)
