# Week 1: 게임 테크랩 입성 (엔진 부트스트랩 & 게임 루프)

## 1. 발제 목표 요약
- 입학시험 결과물(Win32 + DirectX 11 기반 미니 프레임워크)을 바탕으로 **첫 번째 게임잼**을 완수하며 게임 루프의 본질을 체감합니다.
- **필수 요구사항**: 키보드/마우스 입력 처리, 게임의 시작·종료·재시작 상태 흐름, 크레딧 표기, 단독 실행(`Stand-alone`) 가능한 빌드, 사운드·이펙트·UI 등 플레이 완성도 확보.
- 핵심 목적: 그래픽스와 엔진 코드를 별개의 기술이 아니라 **플레이 가능한 게임을 구성하는 런타임 루프**의 관점에서 통합합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

Week 1의 단일 Win32 루프는 현재 에디터(`KurisuEditor`)와 단독 실행 게임(`KurisuGame`)이 동일한 런타임 코어를 공유하는 [`FEngineLoop`](../../Source/Runtime/Launch/LaunchEngineLoop.h) 계층으로 발전했습니다.

```mermaid
flowchart LR
    WinMain["WinMain (LaunchWindows.cpp)"] --> GuardedMain["GuardedMain (Launch.cpp)"]
    GuardedMain --> PreInit["FEngineLoop::PreInit<br/>(Paths, RenderDevice, Swapchain, AssetManager)"]
    PreInit --> Init["FEngineLoop::Init<br/>(PhysX, Cloth, TaskPool, GEngine)"]
    Init --> Loop["Frame Loop (Tick)"]
    Loop -->|"Timer + Input + WindowMsg"| EngineTick["GEngine->Tick(DeltaTime)"]
    EngineTick -->|"Present (Allow Tearing)"| Loop
    Loop -->|"IsEngineExitRequested"| Exit["FEngineLoop::Exit"]
```

- **타겟 엔트리 분리**: [`EntryPoint.h`](../../Source/Runtime/Launch/EntryPoint.h)가 선언한 `GetEngineClass()`와 `ResolveProjectFile()`을 [`EditorEntryPoint.cpp`](../../Source/Editor/EditorEntryPoint.cpp)와 [`GameEntryPoint.cpp`](../../Source/Game/GameEntryPoint.cpp)가 각각 구현하여, 하나의 `KurisuEngine` 정적 라이브러리로 에디터 빌드와 Stand-alone 게임 빌드를 모두 생성합니다.

---

## 3. 주요 구현 및 기술 상세

### 3.1 Win32 윈도우, 타이밍 및 메인 루프
- **엔트리 및 누수 검증**: [`LaunchWindows.cpp`](../../Source/Runtime/Launch/Windows/LaunchWindows.cpp)의 `WinMain`은 크래시 핸들러 등록 후 `GuardedMain`을 호출하고, 종료 시 `FEngineStatics::TotalAllocationCount`를 점검해 해제되지 않은 `UObject` 누수를 검출합니다.
- **고정밀 타이머**: [`WindowsPlatformTime.h`](../../Source/Runtime/Core/Windows/WindowsPlatformTime.h)의 `FWindowsPlatformTime`(`QueryPerformanceCounter` 기반)과 [`EngineTimer.h`](../../Source/Runtime/Core/EngineTimer.h)의 `EngineTimer`가 매 프레임 `DeltaTime` 및 누적 시간을 계산합니다.
- **입력 시스템**: [`InputSystem.h`](../../Source/Runtime/Input/InputSystem.h)의 `FInputSystem`이 `bKeyStates[256]`, `bMouseStates[5]`, 마우스 델타 및 휠 축(`EGameInputAxis`)을 프레임 시작 시 갱신합니다. 게임 모드([`GameEngine.cpp`](../../Source/Runtime/Engine/GameEngine.cpp))에서는 Win32 `ClipCursor`를 이용한 FPS 마우스 캡처와 중앙 리센터링을 지원합니다.

### 3.2 DirectX 11 디바이스 및 스왑체인
- **D3D11 디바이스 초기화**: [`RenderDevice.h`](../../Source/Runtime/Render/RenderDevice.h)의 `FRenderDevice`가 `ID3D11Device`, `ID3D11DeviceContext1` (`VSSetConstantBuffers1` 지원 여부 판별), 그리고 공용 Rasterizer/DepthStencil/Blend/Sampler 상태 객체들을 사전 생성합니다.
- **플립 모델 스왑체인**: [`Swapchain.h`](../../Source/Runtime/Render/Swapchain.h)의 `FSwapchain`은 `DXGI_FORMAT_R8G8B8A8_UNORM`, `BufferCount = 2`, `DXGI_SWAP_EFFECT_FLIP_DISCARD` 구성을 사용하며 `DXGI_FEATURE_PRESENT_ALLOW_TEARING`을 질의해 수직동기 비활성화 시 테어링 프레젠테이션을 지원합니다.

### 3.3 Stand-alone 게임 실행과 게임플레이 루프
- **게임 상태·재시작·크레딧**: 현재 Week 15 결과물인 **Junglefinder**에서는 [`AGameModeBase`](../../Source/Runtime/GameFramework/GameModeBase.h), [`UGameInstance`](../../Source/Runtime/Engine/GameInstance.h), [`UGameplayStatics::OpenLevel`](../../Source/Runtime/Engine/GameplayStatics.h)이 레벨 전환 및 재시작을 담당하며, [`UMainMenuWidget` / `UPauseMenuWidget`](../../Source/Gameplay/MainMenu/MainMenu.h)과 [`IntroCinematic.lua`](../../MyProject/Content/Scripts/IntroCinematic.lua)가 시작·설정·크레딧·종료 흐름을 제공합니다.
- **사운드 및 패키징**: [`FAudioDevice`](../../Source/Runtime/Audio/AudioDevice.h)(miniaudio 백엔드)와 [`Package.ps1`](../../Setup/Packaging/Package.ps1) 스크립트를 통해 실행에 필요한 DLL, 셰이더, `.kproject` 컨텐츠를 묶어 Stand-alone 배포 패키지를 생성합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- Week 1 게임잼 단계에서는 단일 `WinMain` 루프와 최소한의 DX11 드로우 코드로 2D/단순 3D 게임을 작성했으나, 이후 주차가 누적되면서 초기화·루프·종료 책임이 [`FEngineLoop`](../../Source/Runtime/Launch/LaunchEngineLoop.h)로 승격되었고 게임별 진입점은 [`UGameEngine`](../../Source/Runtime/Engine/GameEngine.h)과 `AGameModeBase` 파생 클래스로 완전히 분리되었습니다.
- Week 1의 단독 실행 빌드 요구사항은 현재 Premake5 기반 `KurisuGame` 타겟과 [`Setup/Packaging/Package.ps1`](../../Setup/Packaging/Package.ps1) 자동 패키징 파이프라인으로 제도화되었습니다.

---

## 5. 관련 소스 경로
- [`LaunchWindows.cpp`](../../Source/Runtime/Launch/Windows/LaunchWindows.cpp) — Win32 엔트리 포인트 및 종료 시 메모리 누수 체크
- [`Launch.cpp`](../../Source/Runtime/Launch/Launch.cpp) — `GuardedMain` 및 예외 안전 종료 가드
- [`LaunchEngineLoop.h`](../../Source/Runtime/Launch/LaunchEngineLoop.h) — 엔진 `PreInit` / `Init` / `Tick` / `Exit` 생명주기 관리
- [`EntryPoint.h`](../../Source/Runtime/Launch/EntryPoint.h) — 에디터/게임 타겟 분리 인터페이스
- [`GameEngine.h`](../../Source/Runtime/Engine/GameEngine.h) — Stand-alone `UGameEngine` 구현
- [`InputSystem.h`](../../Source/Runtime/Input/InputSystem.h) — 키보드·마우스 상태 및 축 입력 처리
- [`RenderDevice.h`](../../Source/Runtime/Render/RenderDevice.h) — DirectX 11 디바이스 및 파이프라인 상태 생성
- [`Swapchain.h`](../../Source/Runtime/Render/Swapchain.h) — DXGI Flip-Discard 스왑체인 관리
- [`Package.ps1`](../../Setup/Packaging/Package.ps1) — Stand-alone 게임 배포 패키징 스크립트

---
[아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 2 →](./week02-2d-to-3d.md)
