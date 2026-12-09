# Week 15: The stage is set — Junglefinder (최종 게임잼 & 엔진 총결산)

## 1. 발제 목표 요약
- 14주간 구축한 Kurisu Engine의 모든 서브시스템(렌더링, 물리, 내비게이션, 애니메이션, 사운드, UI, 카메라, Lua 스크립팅)을 결집해 대형 스크린 시연용 게임 **Junglefinder**를 완성합니다.
- 게임 시작·재시작·종료, 조작 가이드, 크레딧 포함 인트로 컷신(Lua), 타격감/연출, Editor 빌드 및 Stand-alone 빌드를 제출합니다.

---

## 2. Junglefinder 아키텍처 개요

**Junglefinder**는 *Viewfinder* 스타일의 1인칭 **사진 촬영·공간 배치 퍼즐 게임**입니다. 플레이어가 카메라로 씬을 찍거나 미리 구워진 `.kphoto` 사진을 월드에 배치하면, 절두체 볼륨 내의 지오메트리가 실시간 3D 솔리드 슬라이싱으로 잘려 나가며 물리·포탈·퍼즐 기믹이 결합된 새 공간이 형성됩니다.

```mermaid
flowchart TD
    Player["APhotoPuzzlePlayerController<br/>(PhotoGameplayState Machine)"]
    Capture["Photo Capture<br/>(UCameraModifier_Photo + Frustum Extract)"]
    Slice["3D Solid Slicing<br/>(TetGen CDT + FMeshCutSolid + UPhotoCuttableComponent)"]
    Place["Atomic Photo Placement<br/>(PhotoPlacementSafety + Frozen Lighting + Backdrop)"]
    Rewind["Time Rewind System<br/>(FRewindSample + FRewindPhotoEvent + RewindVhs.hlsl)"]
    WorldSys["World & Polish<br/>(APortalActor, ACatActor, miniaudio, UUserWidget, IntroCinematic.lua)"]

    Player --> Capture --> Slice
    Player --> Place --> Slice
    Player --> Rewind
    Place --> WorldSys
    Rewind --> WorldSys
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 비파괴 3D 메시 슬라이싱 (TetGen + 3D CDT) & 안전 배치
- **닫힌 메시 사면체 분할**: [`MeshCutCDT.h`](../../Source/Runtime/Render/MeshCutCDT.h)의 `DecomposeClosedMeshWithCDT`가 닫힌 정적 메시의 심(Seam)을 용접하고 **TetGen** 3D Constrained Delaunay Tetrahedralization을 실행한 뒤, 인접 사면체를 볼록 셀(Convex Cell)로 탐욕 병합해 [`StaticMeshClipping.h`](../../Source/Runtime/Render/StaticMeshClipping.h)의 `FMeshCutSolid`(`.solid` 디스크 캐시 지원)를 생성합니다.
- **비파괴 절삭 & 스테이징**: [`PhotoCuttableComponent.h`](../../Source/Gameplay/PhotoPuzzle/PhotoCuttableComponent.h)의 `UPhotoCuttableComponent`가 `StagePhotoMesh` / `CancelStagedPhotoMesh` / `CommitPhotoMesh`와 `PhotoCutHistory` 스택으로 원본 메시를 훼손하지 않고 사진 촬영(교차 추출)과 배치(차집합 절삭) 및 되감기를 처리합니다.
- **배치 안전성 & 보호**: [`PhotoPlacementSafety.h`](../../Source/Gameplay/PhotoPuzzle/PhotoPlacementSafety.h)가 배치 직전 스테이징 콜라이더로 플레이어 캡슐 탈출 가능 여부를 검증해 끼임 시 원자적으로 취소(`Blocked`)하거나 안전하게 밀어낸(`PushedOut`) 뒤 커밋합니다. [`PhotoProtection.h`](../../Source/Gameplay/PhotoPuzzle/PhotoProtection.h)는 촬영/덮어쓰기가 금지된 영역을 보호합니다.

### 3.2 사진 촬영, 프로즌 라이팅 & 5종 사진 스타일
- **촬영 & 베이크 도구**: [`PhotoPuzzle.h`](../../Source/Gameplay/PhotoPuzzle/PhotoPuzzle.h), [`PhotoCaptureCamera.h`](../../Source/Gameplay/PhotoPuzzle/PhotoCaptureCamera.h), [`PhotoBackdropCapture.h`](../../Source/Gameplay/PhotoPuzzle/PhotoBackdropCapture.h), [`PhotoAsset.h`](../../Source/Gameplay/PhotoPuzzle/PhotoAsset.h)가 원경 오프스크린 배경판(`APhotoPuzzleBackdrop`), 추출된 메시 조각, 특수 액터(배터리, 전원 패드, TV, 포탈, 픽업), 썸네일을 `.kphoto`(v4) 에셋으로 묶습니다.
- **프로즌 포토 라이팅**: 촬영 시점의 방향성 광원·환경광·섀도우 깊이 맵(`FFrozenPhotoLightData`)을 사진에 함께 굽고, 배치 시 동적 머티리얼의 `bUseFrozenPhotoLight`와 변환된 `FrozenPhotoWorldToShadowClip`을 적용해 배치 각도에 맞춰 원래 빛과 그림자를 재현합니다.
- **5종 필터 스타일**: `PhotoStyle.hlsli`와 `PhotoFilter.hlsl`로 뷰파인더 프리뷰·배경판·배치 조각에 일관된 필터(기본·흑백·수채화·스케치·픽셀아트)를 적용합니다.

### 3.3 시간 되감기(Rewind), 포탈, 퍼즐 기믹 & 가이드 고양이
- **통합 되감기**: `APhotoPuzzlePlayerController`가 매 프레임 플레이어 상태·상호작용 물체 스냅샷(`FRewindSample`)과 촬영·배치·절삭 트랜잭션(`FRewindPhotoEvent`)을 기록해 Hold / FallRecovery / Quick Rewind를 지원하며, [`RewindVhs.hlsl`](../../EngineResources/Shaders/RewindVhs.hlsl)과 `UPhotoRewindTimeline`으로 시각 피드백을 제공합니다.
- **포탈 & 원근 퍼즐**: [`PortalActor.h`](../../Source/Runtime/GameFramework/Actor/PortalActor.h)의 `APortalActor`가 재귀 `FSceneRenderer`(`bPortalCapture`) 기반의 실시간 포탈 창을 렌더링하고 사진 배치로 절삭 시 작동이 멈췄다 되감기로 복구됩니다. [`PerspectivePhoto.h`](../../Source/Gameplay/PhotoPuzzle/PerspectivePhoto.h)는 시점 정렬 기반 원근 착시 퍼즐을 구현합니다.
- **가이드 고양이 (`ACatActor`)**: [`CatActor.h`](../../Source/Gameplay/PhotoPuzzle/CatActor.h)가 Week 14의 `UNavigationSystemV1` + `UPathFollowingComponent`로 플레이어를 따라다니고, `PostEvaluateAnimation`에서 플레이어 시선 블렌딩을 수행하며, 시야각 밖 이탈 시 Lua 스크립트 [`CatWarpRule.lua`](../../MyProject/Content/Scripts/CatWarpRule.lua)의 규칙으로 플레이어 뒤편에 워프합니다.

### 3.4 UI, 오디오(`miniaudio`) & Lua 시네마틱
- **UI & UIEditor**: [`Source/Runtime/UI/`](../../Source/Runtime/UI/UserWidget.h)의 `UUserWidget` / `FUIDrawList` / `UViewfinderWidget`과 [`FUIEditor`](../../Source/Editor/UIEditor/UIEditor.h)로 메인 메뉴·일시정지·설정·크레딧([`MainMenu.h`](../../Source/Gameplay/MainMenu/MainMenu.h))과 뷰파인더·타임라인·자막 HUD를 제작했습니다.
- **오디오**: [`AudioDevice.h`](../../Source/Runtime/Audio/AudioDevice.h), [`AudioMixer.h`](../../Source/Runtime/Audio/AudioMixer.h), [`AudioPlatformMiniaudio.h`](../../Source/Runtime/Audio/AudioPlatformMiniaudio.h)와 [`PhotoAudio.h`](../../Source/Gameplay/PhotoPuzzle/PhotoAudio.h)가 3D 감쇠 효과음 및 페이드 루프 BGM을 출력합니다.
- **Lua 인트로 시네마틱**: [`IntroCinematic.lua`](../../MyProject/Content/Scripts/IntroCinematic.lua)가 `SetCinematicMode`, `StartCameraFade`, `SetLetterbox(2.39)`, 스켈레탈 캐릭터 보행, `SetViewTargetWithBlend`, 스킵 입력으로 게임 오프닝을 연출합니다.

---

## 4. 엔진 통합 요약
- Junglefinder는 Week 2의 수학/직렬화, Week 5의 2단계 BVH 피킹, Week 7–8의 Forward+ 라이팅/섀도우, Week 9–9+의 Lua/카메라 연출, Week 10–11의 스켈레탈 애니메이션, Week 13의 PhysX 충돌/DOF, Week 14의 NavMesh가 하나의 플레이 경험으로 통합된 최종 검증 무대입니다.

---

## 5. 관련 소스 경로
- [`PhotoPuzzle.h`](../../Source/Gameplay/PhotoPuzzle/PhotoPuzzle.h), [`PhotoAsset.h`](../../Source/Gameplay/PhotoPuzzle/PhotoAsset.h), [`PhotoGameplayState.h`](../../Source/Gameplay/PhotoPuzzle/PhotoGameplayState.h) — 핵심 사진 촬영·배치·리와인드 및 상태 머신
- [`MeshCutCDT.h`](../../Source/Runtime/Render/MeshCutCDT.h), [`StaticMeshClipping.h`](../../Source/Runtime/Render/StaticMeshClipping.h), [`PhotoCuttableComponent.h`](../../Source/Gameplay/PhotoPuzzle/PhotoCuttableComponent.h) — TetGen 3D CDT 솔리드 슬라이싱
- [`PhotoPlacementSafety.h`](../../Source/Gameplay/PhotoPuzzle/PhotoPlacementSafety.h), [`PhotoProtection.h`](../../Source/Gameplay/PhotoPuzzle/PhotoProtection.h), [`PhotoGimmicks.h`](../../Source/Gameplay/PhotoPuzzle/PhotoGimmicks.h) — 안전 배치, 보호 컴포넌트 및 퍼즐 기믹
- [`PortalActor.h`](../../Source/Runtime/GameFramework/Actor/PortalActor.h), [`PerspectivePhoto.h`](../../Source/Gameplay/PhotoPuzzle/PerspectivePhoto.h), [`CatActor.h`](../../Source/Gameplay/PhotoPuzzle/CatActor.h) — 포탈, 착시 퍼즐, 가이드 고양이
- [`MainMenu.h`](../../Source/Gameplay/MainMenu/MainMenu.h), [`UserWidget.h`](../../Source/Runtime/UI/UserWidget.h), [`UIEditor.h`](../../Source/Editor/UIEditor/UIEditor.h) — UI 프레임워크, 메뉴 및 에디터
- [`AudioDevice.h`](../../Source/Runtime/Audio/AudioDevice.h), [`PhotoAudio.h`](../../Source/Gameplay/PhotoPuzzle/PhotoAudio.h) — miniaudio 3D 사운드 시스템
- [`IntroCinematic.lua`](../../MyProject/Content/Scripts/IntroCinematic.lua), [`CatWarpRule.lua`](../../MyProject/Content/Scripts/CatWarpRule.lua) — Lua 인트로 컷신 및 고양이 워프 규칙

---
[← 이전 주차: Week 14](./week14-terrain-and-navigation.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md)
