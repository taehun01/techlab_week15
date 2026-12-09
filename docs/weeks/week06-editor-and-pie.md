# Week 6: Editor Mode and PIE (다중 UWorld & Actor-Component 패턴)

## 1. 발제 목표 요약
- **Editor 모드와 PIE(Play In Editor) 모드**의 역할 차이를 이해하고, 편집 상태를 보존한 채 즉시 플레이/종료할 수 있는 **다중 `UWorld` 및 월드 복제(Duplication)** 구조를 구현합니다.
- 얕은 복사(공유 에셋)와 깊은 복사(인스턴스 서브오브젝트)를 구분하는 객체 복제 패턴을 정립합니다.
- `UWorld` → `ULevel` → `AActor` → `UActorComponent` 계층, `BeginPlay` / `Tick` / `EndPlay` 라이프사이클, `UTextRenderComponent`, `UBillboardComponent`를 구축합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart TD
    EdEngine["UEditorEngine (GEditor)"] --> EdCtx["EditorWorldContext (EWorldType::Editor)"]
    EdEngine --> PIE1["PIEWorldContext (EWorldType::PIE)"]
    EdEngine --> Preview["FPreviewScene (EWorldType::EditorPreview)"]
    EdCtx -->|"StartPlayInEditorSession"| Dup["UWorld::GetDuplicatedWorldForPIE<br/>(StaticDuplicateObjectEx + PPF_DuplicateForPIE)"]
    Dup --> PIE1
    PIE1 -->|"InitializeActorsForPlay"| Begin["AActor::BeginPlay & TickGroup Loop"]
    PIE1 -->|"EndPlayMap"| Clean["CleanupWorld -> Restore EditorWorld"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `UWorld`, `ULevel`, `AActor`, `UActorComponent` 계층
- **월드와 레벨**: [`World.h`](../../Source/Runtime/Engine/World.h)의 `UWorld`는 `EWorldType`(`None`, `Game`, `Editor`, `PIE`, `EditorPreview`)을 가지며, `PersistentLevel`([`Level.h`](../../Source/Runtime/Engine/Level.h))과 `FScene`, `FPhysScene`, `FClothScene`, `FTickTaskManager`, `FCoroutineScheduler`를 소유합니다.
- **액터와 컴포넌트**: [`Actor.h`](../../Source/Runtime/GameFramework/Actor.h)의 `AActor`는 `RootComponent`(`USceneComponent*`)와 `Components` 배열, `PrimaryActorTick`을 가지며, [`ActorComponent.h`](../../Source/Runtime/Components/ActorComponent.h)의 `UActorComponent`가 `RegisterComponent`, `InitializeComponent`, `TickComponent`, `EndPlay` 생명주기를 수행합니다.
- **틱 그룹 (`FTickTaskManager`)**: [`EngineBaseTypes.h`](../../Source/Runtime/Engine/EngineBaseTypes.h)에 정의된 `ETickingGroup`(`PrePhysics`, `DuringPhysics`, `PostPhysics`, `PostUpdateWork`)에 따라 `UWorld::Tick`이 물리 시뮬레이션 전후의 액터/컴포넌트 틱 순서를 보장합니다.

### 3.2 PIE 월드 복제 (`StaticDuplicateObjectEx`)
- **리플렉션 기반 그래프 복제**: [`World.cpp`](../../Source/Runtime/Engine/World.cpp)의 `UWorld::GetDuplicatedWorldForPIE`는 새 `PIEWorld`를 생성한 뒤 `FObjectDuplicationParameters`(`PPF_DuplicateForPIE`)에 `(EditorWorld → PIEWorld)` 및 `(EditorLevel → PIELevel)` 매핑을 시드하고 `StaticDuplicateObjectEx`를 실행합니다.
- **깊은 복사 vs 얕은 복사**: [`DuplicateDataWriter.h`](../../Source/Runtime/Serialization/DuplicateDataWriter.h)와 [`DuplicateDataReader.h`](../../Source/Runtime/Serialization/DuplicateDataReader.h)가 리플렉션 프로퍼티를 순회하며 Outer 체인 내부의 서브오브젝트(`AActor`, `UActorComponent`, 동적 `UObject`)는 새로 복제(Deep Copy)하고, `UStaticMesh`·`UTexture2D`·`UMaterial` 같은 공유 에셋 참조는 포인터를 유지(Shallow Copy)합니다.
- **PIE/SIE 세션 전환**: [`PlayLevel.cpp`](../../Source/Editor/KurisuEd/PlayLevel.cpp)가 뷰포트 내부(`EPlayModeType::InViewport`) 또는 플로팅 창(`InEditorFloating`) PIE를 시작하며, `F8` 키로 플레이어 조작(PIE)과 에디터 카메라 조작(SIE, `ToggleBetweenPIEandSIE`) 간 실시간 전환을 지원합니다.

### 3.3 `UTextRenderComponent` 및 `UBillboardComponent`
- [`UTextRenderComponent`](../../Source/Runtime/Components/TextRenderComponent.h)가 월드 공간 3D 텍스트 렌더링을 컴포넌트화해 제공하며, [`UBillboardComponent`](../../Source/Runtime/Components/BillboardComponent.h)는 에디터 아이콘(`bEditorIcon`) 및 일반 스프라이트 빌보드를 담당합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **수동 `Duplicate()` 오버라이드 → 직렬화 기반 `StaticDuplicateObjectEx`**: Week 6 초기의 클래스별 `Duplicate()` / `DuplicateSubObjects()` 수동 구현은 [`DuplicateDataWriter`](../../Source/Runtime/Serialization/DuplicateDataWriter.h) / `DuplicateDataReader` 기반 자동 그래프 복제로 대체되어 새 `UObject` 서브클래스가 추가돼도 누락 없이 PIE 복제가 동작합니다.
- **단순 `Level->Actors` 순회 → `FTickTaskManager` + `AGameModeBase`**: `AActor` 틱 루프는 물리 전후 의존성을 제어하는 `ETickingGroup` 스케줄러와 `AGameModeBase` / `APlayerStart` / `APlayerController` 스폰 흐름으로 확장되었습니다.
- **Preview World 분리**: 에디터 전용 `EditorPreview` 월드는 [`FPreviewScene`](../../Source/Editor/AssetEditor/FPreviewScene.h)으로 캡슐화되어 9종의 전용 애셋 에디터가 재사용합니다.

---

## 5. 관련 소스 경로
- [`World.h`](../../Source/Runtime/Engine/World.h), [`World.cpp`](../../Source/Runtime/Engine/World.cpp) — `UWorld` 틱 그룹, 라이프사이클 및 `GetDuplicatedWorldForPIE`
- [`Level.h`](../../Source/Runtime/Engine/Level.h), [`Engine.h`](../../Source/Runtime/Engine/Engine.h) — `ULevel` 및 `FWorldContext` 관리
- [`EngineBaseTypes.h`](../../Source/Runtime/Engine/EngineBaseTypes.h) — `ETickingGroup` 및 `FTickTaskManager`
- [`Actor.h`](../../Source/Runtime/GameFramework/Actor.h), [`ActorComponent.h`](../../Source/Runtime/Components/ActorComponent.h) — Actor-Component 코어 클래스
- [`DuplicateDataWriter.h`](../../Source/Runtime/Serialization/DuplicateDataWriter.h), [`DuplicateDataReader.h`](../../Source/Runtime/Serialization/DuplicateDataReader.h) — 객체 그래프 복제 직렬화
- [`PlayLevel.cpp`](../../Source/Editor/KurisuEd/PlayLevel.cpp), [`EditorEngine.h`](../../Source/Editor/KurisuEd/EditorEngine.h) — PIE / SIE 세션 제어
- [`TextRenderComponent.h`](../../Source/Runtime/Components/TextRenderComponent.h), [`BillboardComponent.h`](../../Source/Runtime/Components/BillboardComponent.h) — 텍스트·빌보드 컴포넌트

---
[← 이전 주차: Week 5](./week05-brute-force-optimization.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 6+ →](./week06p-clearing-the-fog.md)
