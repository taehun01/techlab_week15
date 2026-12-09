# Kurisu Engine & Junglefinder

> **크래프톤 정글 게임 테크랩(15주)** 과정에서 **C++20**과 **DirectX 11** 기반으로 바닥부터 구축한 자체 3D 게임 엔진 **Kurisu Engine**과, 해당 엔진의 모든 서브시스템을 결집해 제작한 최종 게임잼 작품 **Junglefinder**입니다.

---

## 프로젝트 개요

**Kurisu Engine**은 Win32 + D3D11 부트스트랩부터 시작해 `UObject` 리플렉션(`KurisuHeaderTool`), RenderGraph 기반 Forward+ 렌더링, PhysX/NvCloth 물리, Recast/Detour 내비게이션, 스켈레탈 애니메이션, 파티클, 오디오, UI, Lua 코루틴 스크립팅, 그리고 도킹 가능한 멀티 뷰포트·전용 애셋 에디터까지 갖춘 자체 게임 엔진입니다.

최종 15주차 게임잼에서 제작한 **Junglefinder**는 *Viewfinder* 스타일의 1인칭 **사진 촬영·비파괴 3D 메시 슬라이싱·공간 배치 퍼즐** 게임으로, 엔진이 제공하는 렌더링·물리·내비게이션·오디오·UI·Lua 시네마틱 파이프라인을 실전 게임플레이로 통합 검증했습니다.

---

## 미디어 쇼케이스

| 구분 | 설명 | 미디어 |
| :--- | :--- | :--- |
| **에디터 뷰포트** | 4분할 멀티 뷰포트, 기즈모, Outliner/Details, 애셋 에디터 | ![Kurisu Editor](docs/resources/editor.png) |
| **Junglefinder 플레이** | 사진 촬영, 3D 솔리드 절삭 배치, 프로즌 라이팅, 포탈 | ![Junglefinder Gameplay](docs/resources/gameplay.png) |
| **플레이 영상 (1분)** | Week 15 최종 게임잼 시연 및 편집 영상 | [1분 플레이 영상 링크](https://github.com/user-attachments/assets/45627801-a9ef-4e91-8d27-2a25cf419ac7) |





---

## 핵심 기능 & 기술 스택

| 영역 | 구현 내용 및 기술 스택 |
| :--- | :--- |
| **코어 & 리플렉션** | `UObject` 계층, `FName` 풀, `TWeakObjectPtr`(UUID 검증), `KurisuHeaderTool`(`.generated.h`), JSON/Binary `FStructuredArchive`, `TDelegate` |
| **렌더링 파이프라인** | DirectX 11, `FRenderGraphBuilder`, Forward+ `32×32` Compute Tile Light Culling, `UberLit.hlsl`, `4096×4096` QuadTree Shadow Atlas (CSM·Spot·Point PCF/PCSS), Projection Decal, Exponential Height Fog, 3-Pass 박막 렌즈 DOF, ACES ToneMap + Auto Exposure, Lens Flare, FXAA |
| **수학 & 최적화** | SSE SIMD 수학, 16-bin SAH 64B 정렬 `TBVH<T>`, 6-평면 비트마스크 프러스텀 컬링, `FOBBTree`, `FTaskPool` 병렬 패킷 수집, CPU/GPU RAII 프로파일러 |
| **애니메이션 & 스키닝** | FBX SDK 임포터 & `.fbx.bin` 베이크, CPU/GPU Skinning(`FGpuSkinVertexFactory`), `UAnimSequence`, `UBlendSpace1D` 위상 동기화, `StateMachine`, `AnimNotify`, `Root Motion`, `.animblueprint` 컴파일러 |
| **물리 & 천** | NVIDIA PhysX 4.1.2(`FPhysScene`, `FBodyInstance`, `PxD6Joint` 래그돌, `PxVehicle`), NVIDIA NvCloth(CPU/DX11, 가상 파티클) |
| **지형 & 내비게이션** | `ALandscape` 청크 지형, 4-이웃 `LOD ≤ 1` 크랙 방지·모핑, 4레이어 RGBA Splatting, `PxHeightField`, Recast/Detour NavMesh & `UPathFollowingComponent` |
| **파티클 & 크래시** | `UParticleSystem`, 18종 모듈, Sprite/Mesh/Beam/Ribbon 4종 이미터, LOD·충돌·이벤트, Win32 SEH `MiniDumpWriteDump`(`.dmp`) |
| **스크립팅 & 카메라** | Lua + `sol2` (`sol::environment` 격리, 0.5초 핫 리로드, 코루틴 스케줄러), `APlayerCameraManager`, 다중 채널 Camera Shake, `USpringArmComponent`, Fade/Letterbox, HitStop/Slomo |
| **오디오 & UI** | `miniaudio` 멀티스레드 믹서 & 3D 감쇠, `UUserWidget` / `FUIDrawList` / MSDF 폰트, 위젯 에디터(`.widget`) |
| **에디터 툴체인** | ImGui 도킹 멀티 뷰포트, PIE/SIE 월드 복제, Undo/Redo(100스텝), 9종 전용 애셋 에디터(`StaticMesh`, `SkeletalMesh`, `AnimSequence`, `AnimBlueprint`, `BlendSpace`, `Material`, `ParticleSystem`, `PhysicsAsset`, `UI`, `Landscape`) |

---

## 아키텍처 요약

엔진 전체 디렉토리 구조, 모듈 의존성, `UObject` 계층도, `RenderGraph` 패스 순서, 서드파티 통합 현황은 **[`docs/architecture.md`](docs/architecture.md)** 에 정리되어 있습니다.

```mermaid
flowchart LR
    Launch["Launch (WinMain / FEngineLoop)"] --> Engine["UEngine (UEditorEngine / UGameEngine)"]
    Engine --> World["UWorld (Editor / PIE / Game / Preview)"]
    World -->|"TickGroups + Coroutines"| Sim["FPhysScene / FClothScene / UNavigationSystemV1 / Lua"]
    World -->|"Scene Proxies + BVH"| Renderer["FSceneRenderer (FRenderGraphBuilder)"]
    Renderer -->|"HDR -> ToneMap -> LDR"| Swapchain["FSwapchain (DX11 Present)"]
```

---

## 주차별 기술 문서 (`docs/weeks/`)

각 문서는 당시 발제 목표와 함께 **현재 Kurisu 엔진 코드베이스에 반영된 최종 아키텍처와 구현 상세**를 정리합니다.

| 주차 | 주제 | 핵심 키워드 | 문서 링크 |
| :--- | :--- | :--- | :--- |
| **Week 1** | 게임 테크랩 입성 | Win32/DX11 부트스트랩, `FEngineLoop`, 타이머, 입력, Stand-alone | [`week01-intro.md`](docs/weeks/week01-intro.md) |
| **Week 2** | 2D World to 3D World | 3D 수학·SSE, `UObject`, 피킹, 기즈모, Undo, `.scene` JSON 직렬화 | [`week02-2d-to-3d.md`](docs/weeks/week02-2d-to-3d.md) |
| **Week 3** | Texture and Wireframe | `FName` 풀, `UClass` RTTI, MSDF 폰트 아틀라스, 빌보드, `FLineBatcher`, AABB | [`week03-texture-and-wireframe.md`](docs/weeks/week03-texture-and-wireframe.md) |
| **Week 4** | OBJ Import, StaticMesh & Multi-Viewport | Wavefront OBJ 파싱·`.obj.bin` 베이크, 다중 섹션 메시, 4분할 스플리터 뷰포트 | [`week04-obj-staticmesh-viewport.md`](docs/weeks/week04-obj-staticmesh-viewport.md) |
| **Week 5** | Brute Force Competition | 16-bin SAH `TBVH`, 6-평면 프러스텀 컬링, 2단계 레이 피킹, `FTaskPool`, RAII Stat | [`week05-brute-force-optimization.md`](docs/weeks/week05-brute-force-optimization.md) |
| **Week 6** | Editor Mode and PIE | 다중 `UWorld`, `StaticDuplicateObjectEx` PIE/SIE 복제, Actor-Component 패턴 | [`week06-editor-and-pie.md`](docs/weeks/week06-editor-and-pie.md) |
| **Week 6+** | Clearing the Fog | `FRenderGraphBuilder`, 핑퐁 타겟, Exponential Height Fog, Scene Depth, FXAA | [`week06p-clearing-the-fog.md`](docs/weeks/week06p-clearing-the-fog.md) |
| **Week 7** | Let There Be Light | Forward+ Shading, `UberLit.hlsl`, Normal Map, `32×32` Compute Tile Light Culling | [`week07-lighting.md`](docs/weeks/week07-lighting.md) |
| **Week 8** | Where there is light, there is also shadow | `QuadTree` 4K Shadow Atlas, CSM 4캐스케이드, 6면 Point Shadow, PCF & PCSS | [`week08-shadow.md`](docs/weeks/week08-shadow.md) |
| **Week 9** | Make sure to delegate | `TDelegate` (UUID 안전), Hit/Overlap 이벤트, Lua(`sol2`) 격리, 핫 리로드, 코루틴 | [`week09-delegate-and-lua.md`](docs/weeks/week09-delegate-and-lua.md) |
| **Week 9+** | Light, Camera, Action! | `APlayerCameraManager`, `UCameraModifier`, Shake, `USpringArmComponent`, Fade/Letterbox, HitStop | [`week09p-light-camera-action.md`](docs/weeks/week09p-light-camera-action.md) |
| **Week 10** | More Than Just Weight | FBX SDK 통합, `.fbx.bin` 베이크, CPU Skinning, `FSkeletalMeshEditor` | [`week10-skeletal-skinning.md`](docs/weeks/week10-skeletal-skinning.md) |
| **Week 10+** | Decal | Projection Decal, Fade In/Out, BVH → SAT(`OBB vs AABB`) → `FOBBTree` 컬링 | [`week10p-decal.md`](docs/weeks/week10p-decal.md) |
| **Week 11** | Let's go, move! | `UAnimSequence`, `UBlendSpace1D`, `StateMachine`, `AnimNotify`, GPU Skinning, AnimBlueprint | [`week11-animation.md`](docs/weeks/week11-animation.md) |
| **Week 12** | Dance of the Dust | Sprite/Mesh/Beam/Ribbon 파티클, LOD/충돌/이벤트, 파티클 에디터, `MiniDump` | [`week12-particles.md`](docs/weeks/week12-particles.md) |
| **Week 13** | DOF2 | PhysX 4.1.2(`PxD6Joint` 래그돌·차량), NvCloth, `PhysicsAssetEditor`, 3-Pass HDR DOF | [`week13-dof2-physics.md`](docs/weeks/week13-dof2-physics.md) |
| **Week 14** | Walk This Way | `ALandscape` 4-이웃 LOD·모핑·스플래팅, `PxHeightField`, Recast/Detour NavMesh | [`week14-terrain-and-navigation.md`](docs/weeks/week14-terrain-and-navigation.md) |
| **Week 15** | **Junglefinder** (Final Game Jam) | 사진 촬영/배치, TetGen 3D CDT 솔리드 슬라이싱, 프로즌 라이팅, 리와인드, 포탈, 가이드 고양이 | [`week15-junglefinder.md`](docs/weeks/week15-junglefinder.md) |

---

## Week 15 Game Jam: Junglefinder

**Junglefinder**는 사진 한 장으로 3차원 세계를 재구성하는 1인칭 퍼즐 게임입니다.
- **비파괴 3D 메시 슬라이싱**: [`MeshCutCDT.h`](Source/Runtime/Render/MeshCutCDT.h)(TetGen 3D CDT + 볼록 셀 병합)과 [`StaticMeshClipping.h`](Source/Runtime/Render/StaticMeshClipping.h)로 씬의 오브젝트를 실시간으로 절삭·추출·되감기합니다.
- **원자적 안전 배치 & 프로즌 라이팅**: 배치 전 플레이어 끼임 탈출을 검증([`PhotoPlacementSafety.h`](Source/Gameplay/PhotoPuzzle/PhotoPlacementSafety.h))하고, 촬영 당시의 광원과 그림자를 배치된 조각에 재현합니다.
- **입체적 퍼즐 시스템**: 재귀 렌더 포탈([`PortalActor.h`](Source/Runtime/GameFramework/Actor/PortalActor.h)), 원근 착시 퍼즐([`PerspectivePhoto.h`](Source/Gameplay/PhotoPuzzle/PerspectivePhoto.h)), Hold/Quick 리와인드, 5종 포토 필터, `miniaudio` 사운드, NavMesh 기반 가이드 고양이(`ACatActor`), Lua 인트로 시네마틱([`IntroCinematic.lua`](MyProject/Content/Scripts/IntroCinematic.lua))으로 구성되어 있습니다.

자세한 구현 내역은 [`docs/weeks/week15-junglefinder.md`](docs/weeks/week15-junglefinder.md)에서 확인할 수 있습니다.

---

## 빌드 및 실행 가이드

### 사전 요구사항
- **OS**: Windows 10 / 11 (x64)
- **IDE**: Visual Studio 2022 / 2026 (`Desktop development with C++`, Windows SDK)
- **도구**: Git, CMake (PhysX SDK가 미리 배치되지 않은 환경에서 `InstallPhysX.ps1` 실행 시 필요)

### 빌드 절차
1. **(필요 시) PhysX 4.1.2 SDK 설치**  
   저장소에 `Source/ThirdParty/PhysX` 바이너리가 없는 경우 아래 스크립트로 지정된 버전의 CPU-only PhysX를 빌드·배치합니다.
   ```powershell
   powershell -ExecutionPolicy Bypass -File Setup\Build\InstallPhysX.ps1
   ```
2. **Visual Studio 솔루션 생성**  
   루트의 [`SlnGenerator.bat`](SlnGenerator.bat)를 실행하면 [`GenerateProjects.ps1`](Setup/Build/GenerateProjects.ps1)이 Premake5를 호출해 [`Kurisu.slnx`](Kurisu.slnx)와 `Build/Projects/*.vcxproj`를 생성합니다. (비ASCII 경로에서 Premake5가 정상 동작하도록 임시 Junction을 자동 생성/정리합니다.)
   ```bat
   SlnGenerator.bat
   ```
3. **컴파일 및 실행**  
   - [`Kurisu.slnx`](Kurisu.slnx)를 Visual Studio에서 열고 `Debug | x64` 또는 `Release | x64` 구성을 선택합니다.
   - 빌드 시 `KurisuHeaderTool`이 선행 빌드되어 `Source/Runtime`, `Source/Editor`, `Source/Gameplay`의 `.generated.h`를 자동 생성합니다.
   - **에디터 실행**: 시작 프로젝트가 기본으로 `KurisuEditor`로 설정되어 있으며 실행 후 프로젝트 브라우저에서 [`MyProject/MyProject.kproject`](MyProject/MyProject.kproject)를 열어 편집 및 PIE를 실행할 수 있습니다.
   - **Stand-alone 게임 실행**: `KurisuGame` 프로젝트를 시작 프로젝트로 설정해 실행하거나, [`Setup/Packaging/Package.ps1`](Setup/Packaging/Package.ps1)로 독립 실행 패키지를 생성합니다.

---

## 담당 및 기여 영역 (My Contributions)

> [!TIP]
> 매주 팀이 로테이션되는 크래프톤 정글 테크랩 특성상, 아래 템플릿에 본인이 직접 설계·구현한 주차와 모듈을 기입해 포트폴리오 요약으로 활용하세요.

- **핵심 담당 시스템**:
  - `<!-- 예: Week 7-8 Forward+ 타일 라이트 컬링 및 QuadTree Shadow Atlas 구현 -->`
  - `<!-- 예: Week 13 PhysX 래그돌 / NvCloth 통합 및 3-Pass DOF 구현 -->`
  - `<!-- 예: Week 15 Junglefinder 3D CDT 메시 슬라이싱 / 리와인드 시스템 구현 -->`
- **트러블슈팅 및 최적화 사례**:
  - `<!-- 예: 문제 상황 → 원인 분석 → 해결 방법 → 정량적 개선 수치 -->`
