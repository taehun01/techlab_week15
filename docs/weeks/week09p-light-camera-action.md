# Week 9+: Light, Camera, Action! (카메라 시스템, 모디파이어, 연출, HitStop)

## 1. 발제 목표 요약
- Game Jam #3 결과물에 시네마틱 연출과 **타격감(Sense of Hitting)**을 강화하고 단독 빌드(`Release`)로 완성합니다.
- Unreal Engine 카메라 아키텍처(**`APlayerCameraManager`**, **`UCameraComponent`**, **`UCameraModifier`**, **`FViewTarget`**)를 이해하고 구현합니다.
- **Camera Shake, Letter Box, Fade In/Out, Spring Arm, Camera Transition, Hit Stop, Slomo(Time Dilation)**, 그리고 선택 학습인 Gamma Correction·Vignetting을 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    PC["APlayerController"] --> PCM["APlayerCameraManager::UpdateCamera(dt)"]
    Target["ViewTarget / PendingViewTarget<br/>(AActor::CalcCamera -> UCameraComponent)"] -->|"BlendViewInfo()"| PCM
    Spring["USpringArmComponent<br/>(Lag + ECC_Camera Sphere Sweep)"] --> Target
    PCM --> Mod["ModifierList (Sorted by Priority)<br/>- UCameraModifier_CameraShake<br/>- UCameraModifier_Photo"]
    PCM -->|"Fade, Letterbox, Vignette"| Overlay["FCameraOverlayRenderer<br/>(CameraOverlay.hlsl)"]
    World["UWorld::GetEffectiveTimeDilation()<br/>(GlobalTimeDilation * HitStop)"] -->|"DeltaTime"| PC
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `APlayerCameraManager` & 부드러운 카메라 전환
- **뷰 정보 & 블렌딩**: [`PlayerCameraManager.h`](../../Source/Runtime/Camera/PlayerCameraManager.h)의 `FMinimalViewInfo`가 위치·회전·FOV·AspectRatio·클립 평면·포스트프로세스 설정을 캡슐화합니다. `SetViewTarget(NewTarget, Params)`는 `FViewTargetTransitionParams`(`Linear`, `Cubic`, `EaseIn`, `EaseOut`, `EaseInOut`, `SmoothStep`)를 따라 이전 뷰와 새 뷰(`PendingViewTarget`)를 보간합니다.
- **카메라 컴포넌트 및 액터**: [`CameraComponent.h`](../../Source/Runtime/Camera/CameraComponent.h)의 `UCameraComponent::GetCameraView`와 [`CameraActor.h`](../../Source/Runtime/Camera/CameraActor.h)의 `ACameraActor`가 씬 내 시네마틱 카메라 배치를 담당합니다.

### 3.2 `UCameraModifier` & 다중 채널 Camera Shake
- **우선순위 체인**: [`CameraModifier.h`](../../Source/Runtime/Camera/CameraModifier.h)의 `UCameraModifier`는 `AlphaInTime`/`AlphaOutTime` 블렌딩과 `Priority`를 가지며, `ApplyCameraModifiers`가 우선순위 오름차순으로 정렬해 `ModifyCamera`를 순차 적용합니다.
- **오실레이터 쉐이크**: [`CameraShakeBase.h`](../../Source/Runtime/Camera/CameraShakeBase.h)의 `UCameraShakeBase`는 7개 `FWaveOscillator` 채널(`LocationX/Y/Z`, `RotationPitch/Yaw/Roll`, `FOV`)에 진폭·주파수·시작 오프셋(`Random` / `Zero`)과 블렌드 인/아웃을 적용합니다. [`CameraModifier_CameraShake.h`](../../Source/Runtime/Camera/CameraModifier_CameraShake.h)는 기준 `BasePOV` 대비 델타만 누적하여 쉐이크 중첩 시 회전 드리프트를 방지합니다.
- **포토 카메라 모디파이어**: Week 15에서 추가된 [`CameraModifier_Photo.h`](../../Source/Runtime/Camera/CameraModifier_Photo.h)가 동일한 모디파이어 슬롯 위에서 조리개/셔터/초점/노출 및 사진 캡처를 제어합니다.

### 3.3 `USpringArmComponent`, Fade/Letterbox/Vignette & HitStop/Slomo
- **Spring Arm ([`SpringArmComponent.h`](../../Source/Runtime/GameFramework/SpringArmComponent.h))**: `ETickingGroup::PostPhysics`에서 실행되며, `ControlRotation` 추종, 위치/회전 보간(`VInterpTo`, `QInterpTo` + `CameraLagMaxDistance`), 그리고 `ECC_Camera` 채널 구체 스윕(`SweepSingleByChannel`)으로 벽 뚫림 방지(Camera Collision)를 수행합니다.
- **스크린 오버레이 후처리**: `APlayerCameraManager`가 애니메이션하는 `FadeAmount`/`FadeColor`와 `LetterboxAmount`/`LetterboxAspect`는 [`CameraOverlayRenderer.h`](../../Source/Runtime/Render/PostProcess/CameraOverlayRenderer.h)와 [`CameraOverlay.hlsl`](../../EngineResources/Shaders/CameraOverlay.hlsl)을 통해 감마/물리적 렌즈 비네팅(`cos^4` 자연 비네팅 + 배럴 광학 비네팅)과 함께 톤매핑 이후 렌더링됩니다.
- **HitStop & Slomo**: [`World.cpp`](../../Source/Runtime/Engine/World.cpp)의 `StartHitStop(Duration, Dilation)`과 `SetGlobalTimeDilation`이 실제 경과 시간(`RealDeltaTime`)에 시간 배율(`0.0001f ~ 20.0f`)을 곱해 월드 틱 `DeltaTime`을 제어하며, Lua([`IntroCinematic.lua`](../../MyProject/Content/Scripts/IntroCinematic.lua))에서도 `StartCameraFade`, `SetLetterbox`, `SetViewTargetWithBlend`를 직접 호출해 시네마틱을 연출합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **카메라 시스템의 게임플레이 확장**: Week 9+에서 구축한 `APlayerCameraManager` + `UCameraModifier` + `Fade/Letterbox` 파이프라인은 Week 13의 물리적 카메라 노출/DOF(`PostProcessSettings`)와 Week 15 Junglefinder의 `UCameraModifier_Photo` 및 Lua 인트로 시네마틱으로 그대로 확장 활용되었습니다.
- **물리 기반 비네팅 추가**: 단순 화면 가장자리 어둡기 효과였던 Vignetting이 카메라 초점 거리·조리개(F-Stop)와 연동되는 광학 비네팅 모델까지 통합되었습니다.

---

## 5. 관련 소스 경로
- [`PlayerCameraManager.h`](../../Source/Runtime/Camera/PlayerCameraManager.h), [`CameraComponent.h`](../../Source/Runtime/Camera/CameraComponent.h), [`CameraActor.h`](../../Source/Runtime/Camera/CameraActor.h) — 카메라 매니저, 컴포넌트 및 액터
- [`CameraModifier.h`](../../Source/Runtime/Camera/CameraModifier.h), [`CameraModifier_CameraShake.h`](../../Source/Runtime/Camera/CameraModifier_CameraShake.h), [`CameraShakeBase.h`](../../Source/Runtime/Camera/CameraShakeBase.h) — 모디파이어 및 오실레이터 쉐이크
- [`SpringArmComponent.h`](../../Source/Runtime/GameFramework/SpringArmComponent.h) — 카메라 랙 및 충돌 회피 스프링 암
- [`CameraOverlayRenderer.h`](../../Source/Runtime/Render/PostProcess/CameraOverlayRenderer.h), [`CameraOverlay.hlsl`](../../EngineResources/Shaders/CameraOverlay.hlsl) — 페이드, 레터박스, 비네팅 후처리
- [`World.h`](../../Source/Runtime/Engine/World.h), [`World.cpp`](../../Source/Runtime/Engine/World.cpp) — `HitStop` 및 `GlobalTimeDilation`

---
[← 이전 주차: Week 9](./week09-delegate-and-lua.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 10 →](./week10-skeletal-skinning.md)
