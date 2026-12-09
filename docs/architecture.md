# Kurisu Engine 아키텍처 가이드

**Kurisu Engine**은 크래프톤 정글 게임 테크랩(15주) 과정을 거치며 C++20과 DirectX 11 기반으로 바닥부터 구축한 자체 3D 게임 엔진입니다. Unreal Engine 스타일의 `UObject` 리플렉션·가비지-안전 약참조·컴포넌트 아키텍처 위에 `FRenderGraphBuilder` 기반 Forward+ 렌더링 파이프라인, PhysX 4.1.2/NvCloth 물리, Recast/Detour 내비게이션, Lua(sol2) 코루틴 스크립팅, 그리고 도킹 가능한 ImGui 멀티 뷰포트 에디터를 통합했습니다.

이 문서는 [`docs/weeks/`](./weeks/week01-intro.md)에 정리된 18개 주차별 기술 문서를 하나의 큰 그림으로 연결하는 종합 아키텍처 허브입니다.

---

## 1. 디렉토리 레이아웃

저장소는 크게 엔진 런타임, 에디터, 게임플레이 모듈, 코드 생성기(KHT), 서드파티, 셰이더 리소스, 빌드·패키징 스크립트로 나뉩니다.

| 경로 | 역할 | 주요 구성 요소 |
| :--- | :--- | :--- |
| `Source/Runtime/` | 게임·에디터 공용 런타임 정적 라이브러리(`KurisuEngine`) | `Launch`, `Core`, `Math`, `Containers`, `UObject`, `Engine`, `GameFramework`, `Components`, `Render`, `Collision`, `Physics`, `Animation`, `Particles`, `Landscape`, `Navigation`, `Camera`, `Script`, `Audio`, `UI`, `Serialization`, `Asset`, `Tasks` |
| `Source/Editor/` | 에디터 애플리케이션(`KurisuEditor`) 및 애셋 에디터 | `KurisuEd`, `LevelEditor`, `Viewports`, `Gizmo`, `Outliner`, `Details`, `ContentDrawer`, `OutputLog`, `AssetEditor`, `StaticMeshEditor`, `SkeletalMeshEditor`, `AnimSequenceEditor`, `AnimBlueprintEditor`, `BlendSpaceEditor`, `MaterialEditor`, `ParticleSystemEditor`, `PhysicsAssetEditor`, `PhysicalMaterialEditor`, `UIEditor`, `Landscape`, `ProjectBrowser`, `Settings` |
| `Source/Gameplay/` | 프로젝트 게임플레이 로직(**Junglefinder** 포함) | `PhotoPuzzle`, `MainMenu`, `Animation`, `Vehicle`, `Moon`, `KurisuCharacter`, `KurisuGameMode` |
| `Source/Game/` | 단독 실행(`KurisuGame`) 엔트리 포인트 | [`GameEntryPoint.cpp`](../Source/Game/GameEntryPoint.cpp) |
| `Source/Programs/KurisuHeaderTool/` | 리플렉션 코드 생성기(`KurisuHeaderTool`) | [`Main.cpp`](../Source/Programs/KurisuHeaderTool/Main.cpp), [`HeaderParser.cpp`](../Source/Programs/KurisuHeaderTool/HeaderParser.cpp), [`CodeGenerator.cpp`](../Source/Programs/KurisuHeaderTool/CodeGenerator.cpp) |
| `Source/ThirdParty/` | 외부 SDK 및 헤더 전용 라이브러리 | `PhysX`, `NvCloth`, `FBX`, `ImGui`, `ImGuiNodeEditor`, `RecastNavigation`, `lua`, `sol2`, `miniaudio`, `TetGen`, `DDSLoader`, `stb`, `json` |
| `EngineResources/` | 엔진 기본 셰이더(`Shaders/*.hlsl, *.hlsli`), 폰트, 아이콘 | [`UberLit.hlsl`](../EngineResources/Shaders/UberLit.hlsl), [`ShadowProjection.hlsl`](../EngineResources/Shaders/ShadowProjection.hlsl) 등 |
| `Setup/` | Premake5 빌드 생성, PhysX 설치, 패키징, 테스트 | [`premake5.lua`](../Setup/Build/premake5.lua), [`GenerateProjects.ps1`](../Setup/Build/GenerateProjects.ps1), [`Package.ps1`](../Setup/Packaging/Package.ps1) |
| `MyProject/` | 기본 게임 프로젝트(**Junglefinder** 씬·스크립트·에셋) | [`MyProject.kproject`](../MyProject/MyProject.kproject), `Content/Scripts/`, `Content/Scenes/` |

---

## 2. 모듈 의존성 및 빌드 계층

Premake5 솔루션([`Kurisu.slnx`](../Kurisu.slnx))은 5개 프로젝트(`KurisuHeaderTool`, `KurisuEngine`, `KurisuEditor`, `KurisuGame`, `Shaders`)로 구성됩니다. `KurisuEditor`와 `KurisuGame`은 정적 라이브러리 `KurisuEngine`을 `UseLibraryDependencyInputs = true`로 링크하여, 각 `.cpp`의 정적 `UClass` 자동 등록 객체(`FAutoRegister`)가 링커에 의해 제거되지 않도록 보장합니다.

```mermaid
flowchart TD
    KHT["KurisuHeaderTool (Pre-Build Codegen)"]
    Runtime["KurisuEngine (Source/Runtime StaticLib)"]
    Gameplay["Source/Gameplay (PhotoPuzzle, MainMenu, Vehicle)"]
    Editor["KurisuEditor (Source/Editor WindowedApp)"]
    Game["KurisuGame (Source/Game Standalone App)"]
    ThirdParty["ThirdParty (DX11, PhysX, NvCloth, FBX, Lua/sol2, Recast, miniaudio, TetGen, ImGui)"]

    KHT -->|".generated.h 생성"| Runtime
    KHT -->|".generated.h 생성"| Editor
    KHT -->|".generated.h 생성"| Gameplay
    ThirdParty --> Runtime
    ThirdParty --> Editor
    Runtime --> Gameplay
    Runtime --> Editor
    Runtime --> Game
    Gameplay --> Editor
    Gameplay --> Game
```

- **단일 엔트리 포인트 분리**: [`EntryPoint.h`](../Source/Runtime/Launch/EntryPoint.h)는 `GetEngineClass()`와 `ResolveProjectFile()`을 선언하고, 에디터 타겟([`EditorEntryPoint.cpp`](../Source/Editor/EditorEntryPoint.cpp))은 `UEditorEngine`과 프로젝트 브라우저를, 게임 타겟([`GameEntryPoint.cpp`](../Source/Game/GameEntryPoint.cpp))은 `UGameEngine`과 `.kproject` 자동 탐색을 바인딩합니다.

---

## 3. 코어 오브젝트 모델, 리플렉션 및 직렬화

### 3.1 `UObject` 계층 및 수명 관리
엔진의 모든 관리 객체는 `UObjectBase` → `UObject` → `UStruct` / `UClass` 체계를 따릅니다. `UObject`는 전역 객체 배열(`GUObjectArray`)에 등록되며 고유한 `UUID`와 `FName`([`NameTypes.h`](../Source/Runtime/Core/NameTypes.h), [`NamePool.h`](../Source/Runtime/Core/NamePool.h))을 가집니다.

```mermaid
classDiagram
    class UObjectBase {
        +UClass* ClassPrivate
        +UObject* OuterPrivate
        +FName NamePrivate
        +EObjectFlags ObjectFlags
    }
    class UObject {
        +uint32 UUID
        +GetClass() UClass*
        +Serialize(FArchive&)
        +Duplicate()
    }
    class UStruct {
        +TArray~FProperty*~ Properties
        +SerializeTaggedProperties()
    }
    class UClass {
        +UClass* SuperClass
        +UObject* ClassDefaultObject
        +TMap~FName, UFunction*~ Functions
    }
    class AActor {
        +USceneComponent* RootComponent
        +TArray~UActorComponent*~ Components
        +BeginPlay()
        +Tick(float)
        +EndPlay()
    }
    class UActorComponent {
        +AActor* Owner
        +TickComponent(float)
        +RegisterComponent()
    }
    class USceneComponent {
        +FTransform RelativeTransform
        +USceneComponent* AttachParent
    }
    class UPrimitiveComponent {
        +FBodyInstance BodyInstance
        +OnComponentBeginOverlap
        +OnComponentHit
    }

    UObjectBase <|-- UObject
    UObject <|-- UStruct
    UStruct <|-- UClass
    UObject <|-- AActor
    UObject <|-- UActorComponent
    UActorComponent <|-- USceneComponent
    USceneComponent <|-- UPrimitiveComponent
```

- **안전한 약참조 (`TWeakObjectPtr<T>`)**: `GUObjectArray`가 제거 시 `RemoveAtSwap`을 사용하므로 단순 포인터 비교 대신 `(ObjectPtr, ObjectClass, ObjectUUID)` 3요소를 `TryGetLiveObjectUUID`로 검증하여 메모리 재사용으로 인한 Dangling 참조를 방지합니다([`WeakObjectPtr.h`](../Source/Runtime/UObject/WeakObjectPtr.h)).
- **리플렉션 코드 생성 (`KurisuHeaderTool`)**: 빌드 전 단계에서 헤더의 `UCLASS`, `USTRUCT`, `UENUM`, `UPROPERTY`, `UFUNCTION` 매크로를 파싱하여 `*.generated.h`를 생성합니다([`HeaderParser.cpp`](../Source/Programs/KurisuHeaderTool/HeaderParser.cpp), [`CodeGenerator.cpp`](../Source/Programs/KurisuHeaderTool/CodeGenerator.cpp)). 이를 통해 Details 패널 자동 편집, Json/Binary 직렬화, Lua 스크립트 바인딩, PIE 월드 복제(`Duplicate`)가 일관되게 동작합니다.
- **직렬화 계층**: `FArchive`와 `FStructuredArchive` 위에 `FBinaryArchiveFormatter`, `FJsonArchiveInputFormatter`, `FJsonArchiveOutputFormatter`를 분리하여 씬(`.scene`), 메쉬 캐시(`.obj.bin`, `.fbx.bin`), 애니메이션(`.anim.bin`), 사진 에셋(`.kphoto`)을 통합 직렬화합니다([`StructuredArchive.h`](../Source/Runtime/Serialization/StructuredArchive.h), [`JsonArchive.h`](../Source/Runtime/Serialization/JsonArchive.h)).

---

## 4. 월드 라이프사이클 & 프레임 루프

### 4.1 `FEngineLoop` 및 `UWorld`
프로세스 시작([`LaunchWindows.cpp`](../Source/Runtime/Launch/Windows/LaunchWindows.cpp)) 시 Windows 크래시 핸들러(MiniDump)를 등록한 뒤 `GuardedMain` → `FEngineLoop` 순으로 초기화와 메인 루프를 실행합니다([`LaunchEngineLoop.cpp`](../Source/Runtime/Launch/LaunchEngineLoop.cpp)).

1. **`PreInit`**: 엔진/프로젝트 경로 확정(`FPaths`), `FRenderDevice`·`FRenderer`·`FWindow`·`FSwapchain` 생성, `FRenderResourceManager`(셰이더 스캔) 및 `UAssetManager` 초기화.
2. **`Init`**: `FPhysicsSystem`(PhysX), `FClothSystem`(NvCloth), `FTaskScheduler`·`FTaskPool` 초기화 후 `GEngine`(`UEditorEngine` 또는 `UGameEngine`) 생성·시작.
3. **`Tick` 루프**:
   - `EngineTimer::Tick()` → `FInputSystem::UpdateInputStates()` → OS 메시지 펌프 & 리사이즈 처리
   - `GEngine->Tick(DeltaTime)`: 등록된 `FWorldContext`(`Editor`, `PIE`, `Game`, `EditorPreview`)별로 `UWorld::Tick` 실행
   - `FWorld` 내부 틱 순서(`GameWorldTick`): `BeginPlay` 처리 → `ETickingGroup::PrePhysics` / `DuringPhysics` → `FPhysScene::Tick`(고정 1/60s 서브스텝) → `PostPhysics` / `PostUpdateWork` → `FCoroutineScheduler::Tick` → `UpdatePhysicsOverlaps` → `FClothScene::Tick` → `APlayerController::UpdateCameraManager` → 지연된 액터 삭제 및 스키닝 갱신
   - `FScene::UpdateAllTransforms()`: 변경된 프리미티브 프록시 트랜스폼을 반영하고 `TBVH<FPrimitiveSceneProxy*>`를 재구축하거나 `Refit()` 수행([`Scene.cpp`](../Source/Runtime/Engine/Scene.cpp))
   - 뷰포트 렌더링 및 `Swapchain->SwapBuffers`

### 4.2 Editor vs PIE(Play In Editor) 격리
`UEditorEngine`은 편집 중인 `EditorWorld`를 보존한 채, PIE 시작 시 `UWorld::GetDuplicatedWorldForPIE`를 호출하여 `PPF_DuplicateForPIE` 플래그로 `UWorld`·`ULevel`·`AActor`·`UActorComponent` 및 서브오브젝트 그래프를 깊은 복사(`StaticDuplicateObjectEx`)합니다([`World.cpp`](../Source/Runtime/Engine/World.cpp), [`EditorEngine.cpp`](../Source/Editor/KurisuEd/EditorEngine.cpp)). 에셋(`UStaticMesh`, `UTexture2D`, `UMaterial` 등)은 얕은 복사로 공유하여 메모리 오버헤드를 최소화합니다.

---

## 5. 렌더링 아키텍처 (`RenderGraph` & Forward+ 파이프라인)

Kurisu Engine의 모든 뷰포트(레벨 에디터 4분할 뷰포트, 애셋 프리뷰, 포탈 캡처, 스탠드얼론 게임)는 [`FRenderGraphBuilder`](../Source/Runtime/Render/RenderGraph/RenderGraph.h)와 [`FSceneRenderer`](../Source/Runtime/Render/SceneRenderer.h)를 통해 동일한 파이프라인으로 렌더링됩니다.

### 5.1 패스 구성 및 실행 순서
`FRenderGraphBuilder`는 외부 타겟(`ImportTexture`)과 패스 간 임시 텍스처(`CreateTexture`, `GTexturePool` 풀링)를 등록받고, 각 패스 실행 전 `UnbindConflictingViews()`로 D3D11 SRV/UAV/RTV 충돌을 자동 해제합니다.

```mermaid
flowchart LR
    Init["InitViews & GatherRenderPackets<br/>(BVH Frustum Cull + Portal Capture)"]
    Sky["Skybox"]
    ShadowDepth["ShadowDepths<br/>(4096x4096 Atlas)"]
    Prepass["DepthPrepass"]
    ShadowProj["ShadowProjection<br/>(4ch ScreenShadowMask)"]
    TileCull["TileLightCulling CS<br/>(32x32 Tiles)"]
    Opaque["ForwardOpaque<br/>(UberLit.hlsl)"]
    Decal["Decal & MaterialOutline<br/>& PortalWindow"]
    Fog["HeightFog<br/>(+ PhotoBackdropPostFog)"]
    Trans["Translucent<br/>(Particles & Mesh)"]
    PostHDR["HDR PostProcess<br/>(DOF -> LensFlare -> Exposure)"]
    ToneMap["ToneMap<br/>(ACES -> LDR)"]
    PostLDR["LDR Passes<br/>(Billboard, Filter, Overlay, FXAA,<br/>Editor Gizmo/Grid, RewindVHS, GameUI)"]

    Init --> Sky --> ShadowDepth --> Prepass --> ShadowProj --> TileCull --> Opaque --> Decal --> Fog --> Trans --> PostHDR --> ToneMap --> PostLDR
```

### 5.2 주요 렌더링 서브시스템
- **Shader & PSO 관리**: [`FRenderResourceManager`](../Source/Runtime/Render/RenderResourceManager.h)가 `EngineResources/Shaders/`를 스캔하여 `EVertexFactoryType`(`Local`, `GpuSkin`, `MeshParticle`, `SpriteParticle`, `Trail`, `Landscape`) × `UberLit.hlsl` 조명 모델(`Gouraud`, `Lambert`, `Phong`, `Unlit`) × 렌더 스타일(`Grayscale`, `Painterly`, `Sketch`, `PixelArt`, `FilmSlice`) 조합을 컴파일하고 35종의 `EPSOType` 파이프라인 상태를 관리합니다.
- **배치 & 인스턴싱**: 불투명 정적 메시는 `(Material, Mesh)` 키로 `FStaticDrawGroup`에 묶여 정렬 오버헤드를 줄이고, D3D11.1 `VSSetConstantBuffers1`(`BindConstantBufferRange`)로 256B 슬롯 정렬된 오브젝트 상수를 고속 바인딩합니다. 파티클은 `DrawIndexedInstanced`를 사용합니다([`Renderer.cpp`](../Source/Runtime/Render/Renderer.cpp)).
- **조명·그림자·포스트프로세스**: Compute Shader 기반 `32×32` 타일 라이트 컬링, `FQuadTree` 패킹 기반 4K `Texture2DArray` 섀도우 아틀라스(CSM 4캐스케이드 / Spot / Point 6면), PCF/PCSS 필터링, 물리 박막 렌즈 모델 3-Pass DOF, ACES 톤매핑 + 3프레임 링 리드백 자동 노출을 지원합니다.

---

## 6. 에디터 아키텍처

에디터([`Source/Editor/`](../Source/Editor/KurisuEd/EditorEngine.h))는 ImGui 도킹과 `FEditorManager` 탭 컨테이너를 중심으로 레벨 에디터와 9종의 전용 애셋 에디터가 동일한 뷰포트·디테일 인프라를 공유합니다.

- **레벨 에디터 (`FLevelEditorTab`)**:
  - [`FViewportsPanel`](../Source/Editor/Viewports/ViewportsPanel.h): Single/QuadSplit 등 다중 레이아웃 스플리터와 Perspective/Orthographic 4뷰포트, 임베디드 PIE 전환 지원.
  - [`FGizmo`](../Source/Editor/Gizmo/Gizmo.h): Location/Rotation/Scale, Local/World 좌표계, 스냅, 멀티 액터 드래그 및 [`FEditorUndoHistory`](../Source/Editor/KurisuEd/EditorUndo.h)(최대 100스텝) 연동.
  - [`FOutlinerPanel`](../Source/Editor/Outliner/OutlinerPanel.h), [`FDetailsPanel`](../Source/Editor/Details/DetailsPanel.h)(리플렉션 프로퍼티 그리드 + 커스텀 레이아웃), [`FContentDrawerPanel`](../Source/Editor/ContentDrawer/ContentDrawerPanel.h)(메시 썸네일 렌더링), [`FOutputLogPanel`](../Source/Editor/OutputLog/OutputLogPanel.h)(로그 및 콘솔 명령 입력).
- **전용 애셋 에디터 (`FAssetEditor` + `FPreviewScene`)**:
  - `StaticMeshEditor`, `MaterialEditor`, `SkeletalMeshEditor`(본 계층 & Cloth Paint), `AnimSequenceEditor`(타임라인 & 노티파이), `AnimBlueprintEditor`(노드 그래프), `BlendSpaceEditor`, `ParticleSystemEditor`(캐스케이드 스타일 모듈 & 커브 에디터), `PhysicsAssetEditor`(래그돌 본/조인트 피킹 & 실시간 시뮬레이션 grab), `PhysicalMaterialEditor`, `UIEditor`(`.widget` 캔버스 편집).

---

## 7. 서드파티 라이브러리 통합 현황

| 라이브러리 | 경로 | 엔진 내 역할 |
| :--- | :--- | :--- |
| **DirectX 11 / DXGI** | Windows SDK | 렌더링 디바이스, 스왑체인, 컴퓨트/렌더 파이프라인 ([`RenderDevice.h`](../Source/Runtime/Render/RenderDevice.h)) |
| **Dear ImGui & ImGuiNodeEditor** | `Source/ThirdParty/ImGui`, `ImGuiNodeEditor` | 에디터 UI, 도킹, 커브/애님 블루프린트 노드 그래프 |
| **NVIDIA PhysX 4.1.2** | `Source/ThirdParty/PhysX` | 강체 충돌, 씬 쿼리, `PxD6Joint` 래그돌, `PxHeightField` 지형, `PxVehicle` 차량 |
| **NVIDIA NvCloth** | `Source/ThirdParty/NvCloth` | CPU/DX11 기반 스켈레탈 메시 천(Cloth) 시뮬레이션 ([`ClothScene.h`](../Source/Runtime/Physics/Cloth/ClothScene.h)) |
| **Autodesk FBX SDK** | `Source/ThirdParty/FBX` | 스켈레탈/정적 메시, 본 계층, 스킨 웨이트, 애니메이션 커브 임포트 |
| **Lua / LuaJIT + sol2** | `Source/ThirdParty/lua`, `sol2` | 액터/게임플레이 스크립팅, 핫 리로드, 코루틴 스케줄링 |
| **Recast & Detour** | `Source/ThirdParty/RecastNavigation` | 지형·정적 메시 기반 NavMesh 베이크 및 최단 경로 탐색 |
| **TetGen** | `Source/ThirdParty/TetGen` | 3D Constrained Delaunay 사면체 분할 (Junglefinder 비파괴 메시 절단) |
| **miniaudio** | `Source/ThirdParty/miniaudio` | 멀티스레드 오디오 믹싱 및 3D 감쇠 사운드 출력 ([`AudioPlatformMiniaudio.h`](../Source/Runtime/Audio/AudioPlatformMiniaudio.h)) |
| **DDSLoader / stb / nlohmann/json** | `Source/ThirdParty/DDSLoader`, `stb`, `json` | DDS/PNG 텍스처 로딩, JSON 씬·에셋 직렬화 |

---

## 관련 문서
- [프로젝트 홈 (README)](../README.md)
- [Week 1: 게임 테크랩 입성](./weeks/week01-intro.md) ~ [Week 15: Junglefinder](./weeks/week15-junglefinder.md)
