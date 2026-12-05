# 프리메이드 사진 에셋 직렬화 및 에디터 베이크 계획

## 개요 및 관련 문서

- [Week15 용어집](../GLOSSARY.md)
- [ADR 0003: 사진 에셋은 원근 절두체 기반 독립 JSON과 분리 PNG로 직렬화한다](adr/0003-baked-photo-asset-format.md)
- [ADR 0007: 배치된 사진 조각은 1단계 로컬 고정 광원(Directional + Ambient)을 사용한다](adr/0007-frozen-local-photo-lighting.md) (1차 구현 당시 구 ADR 0004를 대체)
- [후속 계획: 배치된 사진 조각의 고정 광원 및 그림자](photo-frozen-lighting-plan.md)
- [이슈 트래커 규칙](agents/issue-tracker.md) · [트리아지 라벨](agents/triage-labels.md)

---

## 합의된 스펙 요약 (Parent Spec Issue 초안)

- **제목**: `[Spec] 프리메이드 사진 에셋(.kphoto) 직렬화 및 에디터 베이크 파이프라인`
- **저장소 / 라벨**: `taehun01/techlab_week15` / `ready-for-agent`
- **목표 및 범위**:
  1. **원근 절두체 모델 통일**: 모든 프리메이드 **사진 에셋**을 플레이어가 직접 촬영한 사진과 동일한 원근 절두체(`VolumeInPhoto`, `PhotoToClip`) 및 카메라 시점 기준 배치(`GetPhotoAnchor`) 경로로 통일한다. 기존 `GetBridgePhoto()` 하드코딩, `GrantStarterBridgePhoto()`, `BeginPlay` 자동 지급, `!bCaptured` 바닥 격자 스냅 분기를 제거한다.
  2. **획득 규칙**: 레벨 시작 시 자동 지급 없이 씬에 배치된 **사진 픽업**(`APhotoPickupActor`)을 주웠을 때만 **사진 에셋**을 획득한다.
  3. **파일 분리 및 포맷**: 엔진 표준 JSON(`FStructuredArchive` + `FJsonArchive`, `Version = 1`) 기반 `<Name>.kphoto`와 분리된 `<Name>.png`(썸네일) 및 선택적 `<Name>_Backdrop.png`(`bIncludeBackdrop == true`일 때 **배경판** 텍스처)로 저장한다.
  4. **지오메트리 호환 및 AI 폴백**: 현재 `FPhotoPuzzlePiece`(`APhotoPuzzlePlatform` 정적/물리 + `UMaterial::SerializeMaterialReference` + `FBodyInstance` + `bPhotoCaptureTarget`)와 1:1 호환되도록 `FMeshCutSolid` 셀 데이터를 보존하며, 로드 시 `BuildMeshCutBoundary()`로 렌더 메시와 `CutMaterialSlot`을 복원한다. AI·외부 생성 `.kphoto`에서 `Solid`가 비어 있으면 `MeshPath` 또는 `CapturedMesh`로부터 볼록 `FMeshCutSolid`와 절두체를 자동 생성하는 폴백을 지원한다.
  5. **사진 촬영 카메라(`APhotoCaptureCameraActor`)**: 씬에 배치하는 비파괴 촬영 전용 액터다. 플레이어 조준 UI(`FrameHeightOnScreen = 0.8`)의 크롭 화각과 1:1 일치하도록 수직 FOV를 자동 계산하고 에디터 뷰포트에 촬영 절두체 와이어프레임을 그린다. `OutputAssetPath`에서 PNG 경로를 자동 파생하며, Details 패널에서 **Snap to Editor Viewport**, **Bake Photo**(원본 씬 액터를 자르지 않는 비파괴 2패스 오프스크린 캡처, `bPhotoCaptureTarget == true` 및 `PhotoProtection::CanCapture` 필터), 베이크된 썸네일 PNG 미리보기를 제공한다.
  6. **사진 픽업(`APhotoPickupActor`) 및 단독 썸네일 베이크**: `FString PhotoAssetPath`로 `.kphoto`를 참조하고 에디터에서 경로가 바뀌면 액터 표면 썸네일을 즉시 갱신한다. Details 패널에서 **Browse** 선택, 썸네일 미리보기, **Bake Thumbnail from Photo Data**를 제공한다. 단독 썸네일 베이크는 격리된 프리뷰 월드(`FPreviewScene`)에 현재 열린 레벨의 환경 액터(`DirectionalLight`, `AmbientLight`, `SkySphere`, `HeightFog`)를 복사해(없으면 중립 스튜디오 조명 폴백) `.kphoto` 데이터를 렌더링하며, `.kphoto`의 `bIncludeBackdrop` 설정을 존중해 필요 시 **배경판** PNG·메시도 함께 생성한다.

---

## 티켓 분할 및 의존성 그래프

```mermaid
flowchart LR
    T1["Ticket 1: .kphoto 포맷 및 직렬화·로더"] --> T2["Ticket 2: 사진 픽업 연동 및 배치 경로 통일"]
    T1 --> T3["Ticket 3: 사진 촬영 카메라 및 비파괴 베이크"]
    T1 --> T4["Ticket 4: 사진 픽업 Details UI 및 단독 썸네일 베이크"]
    T2 --> T4
    T2 --> T5["Ticket 5: PhotoPuzzleTest.scene 마이그레이션 및 PIE 검증"]
    T3 --> T5
    T4 --> T5
```

---

## 개별 티켓 명세 (GitHub Issues 발행용)

### Ticket 1: 사진 에셋(.kphoto) 포맷 정의 및 JSON 직렬화·로더 구현

- **라벨**: `ready-for-agent`
- **선행 작업**: 없음
- **대상 파일**:
  - `Source/Runtime/Render/StaticMeshClipping.h`, `Source/Runtime/Render/StaticMeshClipping.cpp` (`FMeshCutSolid` 직렬화/복원 헬퍼 및 경계 메시 재구성 연결)
  - `Source/Runtime/Engine/PhotoCapture.h`, `Source/Runtime/Engine/PhotoCapture.cpp` (오프스크린 렌더 결과를 지정 경로 PNG로 동기/안정 저장하는 유틸리티 확장)
  - `Source/Gameplay/PhotoPuzzle/PhotoAsset.h`, `Source/Gameplay/PhotoPuzzle/PhotoAsset.cpp` (신규)
- **작업 범위**:
  - `FPhotoAssetData` 및 `.kphoto` JSON 직렬화/역직렬화(`FStructuredArchive` + `FJsonArchive`, `Version = 1`) 구현: `Aspect`, `bIncludeBackdrop`, `ThumbnailPath`, `BackdropTexturePath`, `VolumeInPhoto`(6평면), `PhotoToClip`, `PhotoBackdropMesh`, `Pieces[]`(`BoxInPhoto`, `MeshInBox`, `CapturedMeshInPhoto`, `BoxExtent`, `Mobility`, `FBodyInstance`, `UMaterial::SerializeMaterialReference`, `bPhotoCaptureTarget`, `FMeshCutSolid`).
  - `OutputAssetPath`에서 `<Name>.png`, `<Name>_Backdrop.png` 경로를 파생하는 규칙과 상대 경로/프로젝트 경로 정규화 유틸리티 구현.
  - 로드 시 `FMeshCutSolid`에서 `BuildMeshCutBoundary()`로 `CapturedMesh`와 `CutMaterialSlot`을 복원한다.
  - AI·외부 생성 `.kphoto`를 위해 `Solid`가 비어 있을 때 `MeshPath`(예: `"Cube"`) 또는 `CapturedMesh`에서 볼록 `FMeshCutSolid`, 조각 메시, 기본 `VolumeInPhoto`/`PhotoToClip`을 자동 구성하는 폴백 경로를 구현한다.
- **완료 조건**:
  - [ ] `.kphoto` 저장 후 다시 로드했을 때 `VolumeInPhoto`, `PhotoToClip`, `PhotoBackdropMesh`, 각 조각의 `BoxInPhoto`·`MeshInBox`·`Mobility`·`FBodyInstance`·머티리얼·`bPhotoCaptureTarget`·`FMeshCutSolid`가 손실 없이 복원된다.
  - [ ] `FMeshCutSolid`가 포함된 에셋은 로드 시 `CapturedMesh`와 `CutMaterialSlot`이 `BuildMeshCutBoundary()`로 정상 복원된다.
  - [ ] `Solid` 없이 `MeshPath`만 지정한 최소 `.kphoto` JSON도 오류 없이 로드되어 유효한 `FMeshCutSolid`, 렌더 메시, 절두체를 생성한다.
  - [ ] PNG 저장 헬퍼가 지정 경로에 `<Name>.png` 및 `<Name>_Backdrop.png`를 기록하고 `UAssetManager::LoadTexture()`로 즉시 읽을 수 있다.

---

### Ticket 2: 사진 픽업 에셋 연동 및 원근 절두체 사진 배치 경로 통일

- **라벨**: `ready-for-agent`
- **선행 작업**: Ticket 1
- **대상 파일**:
  - `Source/Gameplay/PhotoPuzzle/PhotoInteraction.h`, `Source/Gameplay/PhotoPuzzle/PhotoInteraction.cpp`
  - `Source/Gameplay/PhotoPuzzle/PhotoPuzzle.h`, `Source/Gameplay/PhotoPuzzle/PhotoPuzzle.cpp`
- **작업 범위**:
  - `APhotoPickupActor`에서 `bUseStarterBridgePhoto`를 제거하고 `PhotoAssetPath` (`FString`)를 추가한다. 에디터 속성 변경(`PostEditChangeProperty` / 생성·로드 시점)과 `BeginPlay`에서 `.kphoto`의 썸네일 PNG를 읽어 액터 표면(`PictureMesh`)과 종횡비를 즉시 갱신한다.
  - `APhotoPuzzlePlayerController`에서 `GetBridgePhoto()`, `GrantStarterBridgePhoto()`, `BeginPlay`의 픽업 액터 부재 시 자동 지급 분기, `GetPhotoAnchor()`의 `!bCaptured` 바닥 격자 스냅 분기를 제거한다.
  - `TryPickUp()`에서 `APhotoPickupActor`가 가리키는 `.kphoto`를 `PhotoAsset` 로더로 읽어 `PhotoPieces`, `VolumeInPhoto`, `PhotoToClip`, `PhotoBackdropMesh`, `CapturedTexture`(썸네일), `BackdropTexture`를 채우고, 직접 촬영한 사진과 동일한 `GetPhotoAnchor(..., true, ...)` 경로로 미리보기·배치·**배경판** 생성·리와인드를 수행한다.
  - 리와인드 이벤트(`FRewindPhotoEvent`, `ApplyPhotoEvent`)가 프리메이드 **사진 에셋**의 텍스처·`BackdropTexture`·`PhotoPieces`·`VolumeInPhoto`·`PhotoToClip`·`PhotoBackdropMesh`·`PhotoAssetPath`를 정확히 복원하도록 정리한다.
- **완료 조건**:
  - [ ] 씬에 **사진 픽업**이 없을 때 플레이어는 빈손(사진 없음)으로 시작하며, 자동 지급되는 하드코딩 사진이 없다.
  - [ ] **사진 픽업**에 `PhotoAssetPath`를 지정하면 에디터 뷰포트에서 액터 표면에 해당 썸네일이 즉시 표시된다.
  - [ ] 주운 **사진 에셋**을 조준·회전·**사진 배치**할 때 직접 촬영한 사진과 동일한 원근 절두체 경로(`GetPhotoAnchor`, **절삭 대상** 절삭, 선택적 **배경판** 생성)로 동작한다.
  - [ ] 배치된 프리메이드 사진 조각에 대해 재촬영, 다른 사진으로 반복 절삭, `Movable` 물리 시뮬레이션, 리와인드(홀드/더블 탭)가 모두 정상 동작한다.

---

### Ticket 3: 사진 촬영 카메라 액터 및 에디터 비파괴 베이크 도구 구현

- **라벨**: `ready-for-agent`
- **선행 작업**: Ticket 1
- **대상 파일**:
  - `Source/Gameplay/PhotoPuzzle/PhotoCaptureCamera.h`, `Source/Gameplay/PhotoPuzzle/PhotoCaptureCamera.cpp` (신규)
  - `Source/Editor/Details/DetailCustomization.cpp` 및 신규 Details 커스터마이즈 파일 (게임플레이/에디터 등록 경로 준수)
- **작업 범위**:
  - `APhotoCaptureCameraActor` 구현: 게임 중 숨김 및 충돌 비활성화, 프로퍼티(`OutputAssetPath`, 종횡비 프리셋 `3:2` / `3:4` / 커스텀, `CaptureMaxDepth`, `CaptureWidth`, `bIncludeBackdrop`, `NearClip` 등).
  - 플레이어 카메라의 `FrameHeightOnScreen = 0.8` 크롭 화각과 1:1 일치하는 수직 FOV 및 투영 행렬 자동 계산(조준 UI와 배치 결과 간 원근 오차 제거).
  - 에디터 뷰포트에서 카메라의 실제 촬영 절두체(Near~`CaptureMaxDepth`) 와이어프레임 시각화.
  - 비파괴 2패스 베이크 구현:
    - 1패스: 카메라 시점 오프스크린 렌더링으로 썸네일 PNG(`<Name>.png`) 캡처, 동시에 `bPhotoCaptureTarget == true` 및 `PhotoProtection::CanCapture`를 만족하는 `APhotoPuzzlePlatform`에 대해서만 원본 씬을 수정하지 않고 교집합 메시·`FMeshCutSolid`·머티리얼·물리 설정을 추출.
    - 2패스(`bIncludeBackdrop == true`일 때): 전경 추출 대상 액터만 임시 숨김 처리한 상태로 동일 시점을 오프스크린 렌더링해 `<Name>_Backdrop.png` 저장 및 `PhotoBackdropMesh` 생성 후 즉시 가시성 복원.
    - 모든 데이터를 `<Name>.kphoto`로 저장.
  - Details 패널 커스터마이즈: **Snap to Editor Viewport** 버튼, **Bake Photo** 버튼, 베이크된 썸네일 PNG 실시간 미리보기 위젯.
- **완료 조건**:
  - [ ] 에디터 뷰포트에서 **사진 촬영 카메라**의 촬영 절두체 와이어프레임이 종횡비·`CaptureMaxDepth` 변경에 맞춰 즉시 갱신된다.
  - [ ] **Snap to Editor Viewport** 클릭 시 카메라 위치·회전이 현재 에디터 뷰포트 시점과 일치한다.
  - [ ] **Bake Photo** 실행 후 원본 씬의 어떤 액터도 절삭·삭제·변경되지 않으며, 지정 경로에 `.kphoto`·`<Name>.png`(및 `bIncludeBackdrop` 시 `*_Backdrop.png`)가 생성된다.
  - [ ] Details 패널에 베이크된 썸네일 PNG가 표시되며, `bPhotoCaptureTarget == false` 또는 보호 대상은 전경 조각에서 제외되고 배경에만 담긴다.

---

### Ticket 4: 사진 픽업 Details UI 및 사진 에셋 단독 썸네일 베이크 구현

- **라벨**: `ready-for-agent`
- **선행 작업**: Ticket 1, Ticket 2
- **대상 파일**:
  - `Source/Gameplay/PhotoPuzzle/PhotoAsset.h`, `Source/Gameplay/PhotoPuzzle/PhotoAsset.cpp`
  - `Source/Gameplay/PhotoPuzzle/PhotoInteraction.h`, `Source/Gameplay/PhotoPuzzle/PhotoInteraction.cpp`
  - 에디터 Details 커스터마이즈 (`APhotoPickupActor`용 Details customization)
- **작업 범위**:
  - `APhotoPickupActor` Details 패널 커스터마이즈: `.kphoto` 파일 선택용 **Browse** 버튼, 현재 연결된 썸네일 PNG 미리보기, **Bake Thumbnail from Photo Data** 버튼.
  - `.kphoto` 단독 썸네일 베이크 파이프라인 구현:
    - `FPreviewScene` 기반 격리된 임시 프리뷰 월드를 생성하고, 현재 열린 에디터 월드의 환경 액터(`DirectionalLight`, `AmbientLight`, `SkySphere`, `HeightFog`)를 프리뷰 월드로 복사(광원이 없으면 중립 스튜디오 조명 폴백).
    - `.kphoto`의 `Pieces`를 `PhotoToClip` 시점(원점 기준 사진 로컬 공간)으로 스폰해 1패스 오프스크린 렌더링으로 `<Name>.png` 저장 및 `.kphoto` `ThumbnailPath` 갱신.
    - `.kphoto`의 `bIncludeBackdrop == true`일 때만 전경 조각을 숨긴 2패스 렌더링으로 `<Name>_Backdrop.png`와 `PhotoBackdropMesh`를 함께 갱신.
    - 완료 후 `APhotoPickupActor` 표면 텍스처와 Details 미리보기를 즉시 리로드해 반영.
- **완료 조건**:
  - [ ] `APhotoPickupActor` Details 패널에서 **Browse**로 `.kphoto`를 선택하면 썸네일 미리보기와 뷰포트 액터 표면이 즉시 갱신된다.
  - [ ] 썸네일이 없거나 AI가 만든 `.kphoto`를 연결한 상태에서 **Bake Thumbnail from Photo Data**를 누르면 격리 프리뷰 월드에 현재 레벨 환경광/스카이를 반영한 썸네일 PNG가 생성된다.
  - [ ] 현재 씬의 벽·바닥 등 다른 오브젝트가 단독 베이크된 썸네일에 겹쳐 찍히지 않는다.
  - [ ] `.kphoto`의 `bIncludeBackdrop == false`면 썸네일만 생성되고, `true`면 **배경판** PNG와 메시까지 함께 생성된다.

---

### Ticket 5: PhotoPuzzleTest.scene 다리 사진 에셋 마이그레이션 및 PIE 통합 검증

- **라벨**: `ready-for-agent`
- **선행 작업**: Ticket 2, Ticket 3, Ticket 4
- **대상 파일**:
  - `MyProject/Content/PhotoPuzzle/Bridge.kphoto`, `MyProject/Content/PhotoPuzzle/Bridge.png` (신규 베이크 에셋)
  - `MyProject/Content/Scenes/PhotoPuzzleTest.scene` (`StarterBridgePhoto` 갱신)
- **작업 범위**:
  - **사진 촬영 카메라**를 사용해 다리 구조물을 `Content/PhotoPuzzle/Bridge.kphoto` + `Bridge.png`로 베이크한다.
  - `PhotoPuzzleTest.scene`의 `StarterBridgePhoto`(`APhotoPickupActor`)가 `Content/PhotoPuzzle/Bridge.kphoto`를 참조하도록 갱신하고 레거시 프로퍼티를 정리한다.
  - PIE에서 전체 루프 통합 검증을 수행한다.
- **완료 조건**:
  - [ ] `PhotoPuzzleTest.scene` 로드 시 에디터 뷰포트의 `StarterBridgePhoto` 표면에 `Bridge.png`가 정상 표시된다.
  - [ ] PIE 시작 시 빈손 상태에서 `StarterBridgePhoto`를 주워 조준·회전·**사진 배치**했을 때 조준 이미지와 배치된 다리 3D 메시의 위치·크기·원근이 1:1 일치한다.
  - [ ] 배치된 다리 조각 재촬영, 기존 플랫폼과의 상호 절삭, R 홀드 및 R 더블 탭 **리와인드 마커** 복원이 모두 정상 동작한다.

---

## GitHub Issues 발행 절차 안내

[이슈 트래커 규칙](agents/issue-tracker.md)에 따라 아래 순서로 발행한다 (`gh` 사용 시 `--repo taehun01/techlab_week15`, 본문 `--body-file`, 라벨 `ready-for-agent`).

1. **Parent Spec 이슈 생성**: 위 `합의된 스펙 요약`으로 이슈를 생성한다.
2. **구현 티켓 5건 순차 생성 (의존성 순서)**:
   - Ticket 1 생성 후 Parent Spec의 하위 이슈(sub-issue)로 연결.
   - Ticket 2, Ticket 3 생성 후 Parent Spec 하위 연결 및 Ticket 1을 blocker 의존성(`Blocked by`)으로 등록.
   - Ticket 4 생성 후 Parent Spec 하위 연결 및 Ticket 1, Ticket 2를 blocker로 등록.
   - Ticket 5 생성 후 Parent Spec 하위 연결 및 Ticket 2, Ticket 3, Ticket 4를 blocker로 등록.
