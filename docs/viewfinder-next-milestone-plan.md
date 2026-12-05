# Viewfinder 원작 격차 해소 및 다음 마일스톤 발전 계획

`/grill-with-docs` 인터뷰(Q1~Q15)에서 합의된 다음 마일스톤의 목표, 단계별 구현 범위, 완료 기준, 그리고 후속 분리 트랙을 정리한 로드맵 문서다.

## 1. 목표 및 범위 원칙

- **최우선 축 (핵심 착시·감각 폴리싱 + 기존 기믹 완성)**: 이미 구축된 비파괴 **사진 촬영**, 원자적 **사진 배치**, 오목 메시 절삭 코어 위에 사운드·로컬 고정 광원·**사진 필터** 일관성·**카메라 모드**·**순간이동기** 단일화·기존 3대 기믹 보강·리와인드 UX를 더해 Viewfinder 원작에 근접한 플레이 체감을 완성한다.
- **트랙 분리**: 원작 중후반 신규 기믹(청사진, 허브 터미널, 동반자/공중전화/토모다치), 일반 오브젝트(`AStaticMeshActor` 등) 절삭 컴포넌트 분리, 정적 섀도우맵 2단계, 복사본 화질 열화(`#32`), 대규모 환경 아트 밀도 리모델링(`#20`), 비-원작 과제 백로그(`#8`, `#12`, `#13`)는 본 마일스톤 범위에서 제외하고 별도 트랙으로 관리한다.

## 2. 참조 문서 및 ADR

- [Week15 용어집](../GLOSSARY.md)
- [Viewfinder 레퍼런스 분석](viewfinder-analysis/index.html)
- [ADR 0001: 사진 배치를 한 번의 월드 변경으로 적용](adr/0001-atomic-photo-placement.md)
- [ADR 0002: Lua에서 촬영 대상과 절삭 대상을 정한다](adr/0002-lua-photo-target-policy.md)
- [ADR 0003: 사진 에셋은 원근 절두체 기반 독립 JSON과 분리 PNG로 직렬화한다](adr/0003-baked-photo-asset-format.md)
- [ADR 0005: 오목 메시 절삭은 1차 엔진 내 BSP와 2차 CDT 에디터 베이크로 단계적 확장한다](adr/0005-concave-mesh-slicing-cdt-bake-roadmap.md)
- [ADR 0006: 런타임 사진 촬영은 원본을 절삭하지 않고 비파괴로 복제한다](adr/0006-non-destructive-photo-capture.md)
- [ADR 0007: 배치된 사진 조각은 1단계 로컬 고정 광원(Directional + Ambient)을 사용한다](adr/0007-frozen-local-photo-lighting.md)
- [ADR 0008: 모든 스테이지 출구를 APortalActor로 단일화하고 크로스맵 원형 창은 발광 스크린으로 처리한다](adr/0008-unified-portal-actor-with-crossmap-fallback.md)
- [사진 고정 광원 후속 계획](photo-frozen-lighting-plan.md)

---

## 3. 단계별 구현 계획 (의존성 순서)

### 발행된 Phase 스펙 이슈

| Phase | 스펙 이슈 | 선행 조건 (`Blocked by`) |
|---|---|---|
| Phase 1 | [#73](https://github.com/taehun01/techlab_week15/issues/73) `[Spec][Phase 1] 즉석 사진 촬영·배경판 버그 수정 및 사진 배치 플레이어 끼임 방지` | 없음 |
| Phase 2 | [#74](https://github.com/taehun01/techlab_week15/issues/74) `[Spec][Phase 2] 배치 사진 1단계 로컬 고정 광원, 사진 필터 4단계 일관화 및 사진 에셋 v2 확장` | `#73` |
| Phase 3 | [#75](https://github.com/taehun01/techlab_week15/issues/75) `[Spec][Phase 3] 카메라 모드 분리, 다중 사진 부채꼴 인벤토리 및 배치 타격감·한글 HUD 개편` | `#73`, `#74` |
| Phase 4 | [#76](https://github.com/taehun01/techlab_week15/issues/76) `[Spec][Phase 4] 순간이동기 단일화, 엔딩 연결 및 고정 카메라·전원 케이블·복사기 기믹 보강` | `#73`, `#75` |
| Phase 5 | [#77](https://github.com/taehun01/techlab_week15/issues/77) `[Spec][Phase 5] 리와인드 타임라인 미니 썸네일 및 누락 기믹 상태 복원 완성` | `#74`, `#76` |
| Phase 6 | [#78](https://github.com/taehun01/techlab_week15/issues/78) `[Spec][Phase 6] 사운드 이벤트 시스템 구축 및 전체 캠페인 통합 검증` | `#75`, `#76`, `#77` |

### Phase 1 — 핵심 버그 수정 및 배치 안전성 보강

- **즉석 촬영 인벤토리 선택 버그 수정** (`Source/Gameplay/PhotoPuzzle/PhotoPuzzle.cpp` — `FinishPhotoCapture`)
  - 기존 사진이 인벤토리에 있을 때 새 사진을 찍어도 선택 슬롯이 바뀌지 않던 `AddPhotoToInventory(..., false)`를 `true`로 바로잡고, 상태 문구도 새 슬롯 기준으로 평가한다.
- **배경판 포탈 잔상 버그 수정** (`Source/Gameplay/PhotoPuzzle/PhotoPuzzle.cpp` — `CollectCapturedActorsInVolume`)
  - 촬영 볼륨 내 `APortalActor` 수집 시 `OutSourceActors`에 추가해 오프스크린 **배경판** 캡처에서 전경 **순간이동기**가 숨겨지도록 한다.
- **죽은 입력 분기 제거** (`Source/Gameplay/PhotoPuzzle/PhotoPuzzle.cpp` — `InputKey`)
  - 도달 불가능한 중복 `else if (SeatedChair.IsValid())` 분기를 제거한다.
- **사진 배치 시 플레이어 끼임 방지** (`UpdatePlacement`, `PlacePhoto`)
  - 새로 생성되는 사진 조각과 플레이어 캡슐이 겹칠 경우 안전 위치로 밀어내며, 유효한 안전 공간이 없으면 배치를 차단하고 안내 문구를 표시한다. (일반 오브젝트 절삭 확장은 후속 트랙으로 분리)
- **완료 기준**:
  - 사진 2장 이상 연속 촬영 시 즉시 최신 사진이 선택·유지된다.
  - **순간이동기** 앞 촬영 후 배치해도 **배경판**에 포탈 잔상이 남지 않는다.
  - 발밑·몸통 겹침 위치에 **사진 배치** 시 플레이어가 지형 속에 끼지 않고 안전하게 밀려나거나 배치가 차단된다.

### Phase 2 — 2D→3D 착시·로컬 고정 광원·사진 필터 일관화

- **`.kphoto` `Version = 2` 확장** (`Source/Gameplay/PhotoPuzzle/PhotoAsset.h`, `PhotoAsset.cpp`)
  - [ADR 0007](adr/0007-frozen-local-photo-lighting.md)에 따라 주 `DirectionalLight` 로컬 방향·색·강도와 `AmbientLight` 색·강도를 저장하고, 현재 누락된 `CapturedActors`(배터리·전원 패드·TV·정적 메시·**순간이동기**) 직렬화를 추가한다. `Version = 1` 에셋은 누락 필드 기본값으로 하위 호환한다.
- **1단계 로컬 고정 광원 셰이딩** (`EngineResources/Shaders/UberLit.hlsl` 및 드로우 경로)
  - `bUseFrozenPhotoLight` 분기를 추가해 배치된 사진 조각이 `SceneLights`와 `ScreenShadowMask` 대신 `PlacementAnchor`로 회전 복원된 사진 로컬 광원(`Directional + Ambient`)을 사용하도록 한다.
- **사진 필터 4단계 일관화** (`PhotoBackdropCapture.cpp`, `SceneRenderer.cpp`, `PhotoPuzzle.cpp`)
  - `AFilterMachineActor`의 5종 **사진 필터**(기본·흑백·수채화·스케치·픽셀아트)가 **카메라 모드** 뷰파인더 프리뷰, 촬영 썸네일, **배경판**, 배치된 3D 조각과 복제 액터(배터리·전원 패드·TV) 머티리얼까지 일관되게 적용되도록 공통 2D 스타일 패스와 머티리얼 전파를 구현한다.
- **완료 기준**:
  - 사진을 `90°`/`180°` 회전하거나 어두운 실내에 **사진 배치**해도 촬영 당시 밝기·색온도·광원 방향이 유지된다.
  - 필터 변경 후 촬영·배치 시 뷰파인더, 썸네일, **배경판**, 3D 조각·복제 액터의 스타일이 일치한다.
  - v1/v2 `.kphoto` 모두 로드·배치 및 `CapturedActors` 복제가 정상 동작한다.

### Phase 3 — 카메라 모드·다중 인벤토리·배치 타격감 UX 개편

- **카메라 모드 분리** (`PhotoPuzzle.cpp`, `UPhotoPuzzleFrame`)
  - `F` 키를 **카메라 모드** 토글로 변경한다(사진을 들고 있을 때도 `F`로 카메라 모드로 즉시 전환).
  - **카메라 모드** 진입 시에만 뷰파인더 브래킷, 남은 필름 수, 현재 **사진 필터** 프리뷰를 표시하고, `LMB`로 셔터 촬영, `RMB` 또는 `F`로 카메라 내리기, `H`로 `3:2`↔`3:4` 비율 전환을 수행한다.
- **다중 사진 인벤토리 및 배치 연출 보강** (`UPhotoPuzzleImage`, `PhotoHUD`)
  - 좌하단 부채꼴(fanned cards) 다중 사진 인벤토리 UI를 구현하고 `Q` 전환과 연동한다.
  - `UPhotoPuzzleImage::Paint`에서 `HoldProgress`를 실제 진행 링/게이지로 렌더링하고, 배치 확정 순간의 스냅·이펙트·카메라 피드백 및 3D 카드/카메라 프롭 모션을 보강한다(1인칭 스켈레탈 손 애니메이션은 범위 제외).
- **HUD 프롬프트 한글 통일** (`PhotoPuzzle.cpp` — `PhotoPrompt`)
  - 영문·한글이 혼재된 조작 안내 및 상태 문구를 일관된 한글 문구로 통일한다.
- **완료 기준**:
  - 맨손 상태에서 상시 뷰파인더 테두리가 사라지고 `F` → `LMB` 흐름으로 촬영한다.
  - 사진 2장 이상 보유 시 부채꼴 카드 UI와 `LMB` 홀드 배치 진행률이 화면에 표시된다.

### Phase 4 — 순간이동기 단일화 및 기존 기믹 원작 수준 보강

- **순간이동기(`APortalActor`) 단일화 및 엔딩 연결** (`Source/Runtime/GameFramework/Actor/PortalActor.h/.cpp`, `VF_01`~`VF_06`)
  - [ADR 0008](adr/0008-unified-portal-actor-with-crossmap-fallback.md)에 따라 `APortalActor`가 `DestinationCameraName` 없이 `NextMapPath` 또는 엔딩 트리거만으로 동작하도록 확장하고, 크로스맵 원형 창에 발광 스크린 + 원형 확장 트랜지션을 적용한다.
  - `VF_01`~`VF_06`의 `APhotoPuzzleExit`를 `APortalActor`로 전면 교체하고 `APhotoPuzzleExit`를 폐기한다.
  - `VF_06_Ch3InstantCamFinale`의 최종 **순간이동기** 통과 시 엔딩/크레딧 화면(메인 메뉴 복귀 포함)으로 전환한다.
- **고정 카메라 프리뷰 및 셀프 타이머** (`AFixedCameraStandActor`, `PhotoPuzzle.cpp`)
  - `[E]` 상호작용 시 즉시 블라인드 촬영 대신 고정 카메라 시점 프리뷰에 진입한다.
  - `LMB`로 즉시 촬영하거나 `T`로 3초 셀프 타이머를 시작해 플레이어 시점으로 복귀할 수 있으며, 카운트다운 중 렌즈 앞 이동·배터리 배치 후 자동 촬영된다. 도중 `R` 리와인드 시 타이머를 취소한다.
- **전원 케이블 시각화** (`APhotoPowerCable`, `APhotoPowerPad`)
  - 경유점 배열로 바닥·벽 세그먼트를 그리는 경량 시각 액터 `APhotoPowerCable`을 추가해 연결된 `APhotoPowerPad` 상태를 구독하고 미전원(적/어두움) ↔ 전원 공급(녹/발광)을 전환한다. **전원 케이블**은 **촬영 대상**과 **절삭 대상**에서 제외하며 `VF_02`, `VF_04`, `VF_05`, `VF_06`에 배치한다.
- **복사기 연출 보강** (`APhotoCopierActor`)
  - 복사 진행 시각 연출 및 잔여 복사 횟수 표시를 보강한다(복사본 화질 열화 `#32`는 보류).
- **완료 기준**:
  - `VF_01`~`VF_06` 모든 출구가 `APortalActor`로 작동하고, **사진 배치** 절삭 시 비활성화·리와인드 시 복구된다.
  - `VF_06` 클리어 후 엔딩/크레딧 화면 진입 및 메인 메뉴 복귀가 동작한다.
  - 고정 카메라 3초 셀프 타이머로 플레이어/배터리 촬영 퍼즐과 전원 케이블 점등 전환이 검증된다.

### Phase 5 — 리와인드 UX 및 상태 복원 완성

- **타임라인 미니 썸네일** (`UPhotoRewindTimeline`)
  - 리와인드 바 위의 **리와인드 마커** 위치에 해당 촬영/배치 사진의 미니 썸네일을 함께 렌더링한다.
- **누락 상태 복원** (`PhotoPuzzle.cpp`, `PhotoGimmicks.cpp`)
  - `ActiveCameraFilter` 상태 스냅샷 및 되감기 복원을 추가한다.
  - `APhotoPowerDoor` 개폐 진행도 및 고정 카메라 셀프 타이머 상태를 되감기와 동기화하고, 자막·의자 상태 정합성을 보강한다.
- **완료 기준**:
  - 리와인드 중 타임라인 위에서 촬영/배치 사진 썸네일을 식별할 수 있고, 필터 전환·전원 문·고정 카메라 타이머 도중 `R` 홀드/더블 탭 되감기 후 상태 어긋남이 없다.

### Phase 6 — 사운드 시스템(`#16`) 및 캠페인 통합 검증

- **사운드 이벤트 매니저 및 기본 에셋 배치** (`PhotoAudio`, `USoundWave`, `UAudioComponent`)
  - `Source/Runtime/Audio` 기반으로 `PhotoAudio` 매니저를 구성하고, 코드 생성/CC0 기본 WAV(셔터, 폴라로이드 넘김, 배치 스냅, VHS 되감기, 발소리/점프, 배터리/전원/전원 문, **순간이동기**, 축음기/자막, UI 클릭/호버, 스테이지 BGM)를 배치·연결해 설정 패널 볼륨과 연동한다.
- **전체 캠페인 통합 검증**
  - `MainMenu` → `VF_00`~`VF_06` → 엔딩/크레딧 전 구간 플레이, 리와인드, 소프트락 여부 및 `stat slicing` 프레임 예산(16.7ms)을 최종 점검한다.
- **완료 기준**:
  - 전 이벤트가 무음 없이 재생되고 마스터 볼륨 설정에 반응한다.
  - `MainMenu`부터 `VF_06` 엔딩까지 중단·크래시·소프트락 없이 완주 가능하다.

---

## 4. 별도 트랙 / 후속 마일스톤 (Out of Scope)

- **일반 오브젝트 절삭 컴포넌트 분리** (Q7): `AStaticMeshActor` 등 일반 액터의 절삭 로직을 별도 컴포넌트로 분리해 opt-in 적용.
- **사진 고정 광원 2단계 — 정적 섀도우맵 스냅샷** ([ADR 0007](adr/0007-frozen-local-photo-lighting.md), [후속 계획](photo-frozen-lighting-plan.md)): 1단계 성능·메모리 계측 후 그림자 패턴 고정 도입 여부 결정.
- **복사기 화질 열화** (`#32`, Q8): 복사 횟수에 따른 화질 저하 효과.
- **신규 원작 중후반 기믹** (Q1): 청사진(Blueprint), 허브 터미널(스테이지 재선택), 동반자(CAIT)·공중전화·토모다치.
- **대규모 스테이지 환경 아트 리모델링** (`#20`, Q14): `VF_01`~`VF_06`을 `VF_00` 수준 밀도로 끌어올리는 아트/환경 패스.
- **비-원작 프로젝트 백로그** (Q5): 게임패드 입력·진동(`#8`), 엔진 특수 컴포넌트 퍼즐(`#12`), 스코어 시스템(`#13`).
