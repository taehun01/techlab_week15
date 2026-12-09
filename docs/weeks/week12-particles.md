# Week 12: Dance of the Dust (파티클 시스템, 에디터, 반투명 & MiniDump)

## 1. 발제 목표 요약
- 반투명(Translucent) 렌더링 순서 정렬, Alpha Blend / Additive 블렌딩, **Sprite & Mesh Particle** 인스턴싱 렌더링을 구현합니다.
- `UParticleSystem` → `UParticleEmitter` → `UParticleLODLevel` → `UParticleModule` 아키텍처와 페이로드 기반 대량 파티클 메모리 풀, **Cascade 스타일 Particle System Editor**를 구축합니다.
- 선택 학습 항목인 **Particle LOD, Particle Collision / Event, Beam Emitter, Ribbon Emitter**와 Windows 예외 처리 기반 **MiniDump(`.dmp`)** 생성·심볼 서버 연동을 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    Asset["UParticleSystem (.particle)<br/>Emitters + LODLevels + Distributions"] --> PSC["UParticleSystemComponent"]
    PSC -->|"CreateInstance by TypeData"| Inst["EmitterInstances<br/>(Sprite / Mesh / Beam / Ribbon)"]
    Inst -->|"Pre-allocated ParticleData + Payload + Indices"| Tick["Tick: UpdateLOD -> Kill -> UpdateModules -> Spawn"]
    Tick -->|"DispatchEvents & Delegates"| Events["EventGenerator / EventReceiver<br/>& OnParticleCollide / Spawn / Death"]
    Tick -->|"SendRenderDynamicData"| Proxy["FParticleSystemSceneProxy"]
    Proxy -->|"Back-to-Front Sort -> Translucent Pass"| Render["DrawIndexedInstanced<br/>(Sprite / Mesh / Trail Shaders)"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `UParticleSystem`, 모듈 파이프라인 & 4종 이미터
- **에셋 계층**: [`ParticleSystem.h`](../../Source/Runtime/Particles/ParticleSystem.h) → [`ParticleEmitter.h`](../../Source/Runtime/Particles/ParticleEmitter.h) → [`ParticleLODLevel.h`](../../Source/Runtime/Particles/ParticleLODLevel.h) → [`ParticleModule.h`](../../Source/Runtime/Particles/ParticleModule.h)로 구성됩니다. `UParticleEmitter::Build()`가 모든 모듈의 `FFloatDistribution` / `FVectorDistribution`([`Distributions.h`](../../Source/Runtime/Particles/Distributions.h)) 룩업 테이블을 베이크하고, 모듈별 `RequiredBytes()`를 합산해 `ParticleSize`와 `ModuleOffsetMap`을 사전 계산합니다.
- **18종 모듈 (`Source/Runtime/Particles/Module/`)**: `Required`, `Spawn`, `Lifetime`, `Location`, `Velocity`, `Acceleration`, `Size`, `SizeMultiplyLife`, `Color`, `ColorOverLife`, `SubUV`, `Collision`, `MeshRotationRate`, `BeamNoise`, `EventGenerator`, `EventReceiverSpawn`, `EventReceiverKillAll`, 그리고 3종 `TypeData`(`Mesh`, `Beam`, `Ribbon`)을 구현했습니다.
- **4종 이미터 인스턴스**: [`ParticleEmitterInstance.h`](../../Source/Runtime/Particles/ParticleEmitterInstance.h)(Sprite), [`ParticleMeshEmitterInstance.h`](../../Source/Runtime/Particles/ParticleMeshEmitterInstance.h)(Mesh), [`ParticleBeamEmitterInstance.h`](../../Source/Runtime/Particles/ParticleBeamEmitterInstance.h)(Beam), [`ParticleRibbonEmitterInstance.h`](../../Source/Runtime/Particles/ParticleRibbonEmitterInstance.h)(Ribbon)가 단일 연속 메모리 블록(`ParticleData` + `ParticleIndices`)과 페이로드를 관리합니다.

### 3.2 파티클 LOD, 충돌·이벤트 & 인스턴스 렌더링
- **LOD & 충돌**: [`ParticleSystemComponent.h`](../../Source/Runtime/Components/ParticleSystemComponent.h)가 카메라 거리 제곱으로 `LODLevels`를 선택하며, `UParticleModuleCollision`은 프레임당 1회 `Scene.BVH.Query`로 후보군을 수집(`GatherSweepCandidates`)해 스윕 충돌을 수행하고 `EventGenerator` / `EventReceiver` 및 `OnParticleCollide`·`OnParticleSpawn`·`OnParticleDeath`·`OnParticleBurst` 델리게이트/Lua 콜백을 발생시킵니다.
- **반투명 정렬 & 인스턴싱**: [`ParticleSystemRender.h`](../../Source/Runtime/Engine/ParticleSystemRender.h)와 [`ParticleSystemSceneProxy.h`](../../Source/Runtime/Engine/ParticleSystemSceneProxy.h)가 렌더 데이터를 생성하며, `FRenderQueue::Sort()`에서 카메라 거리 역순(Back-to-Front)으로 정렬한 뒤 `Translucent` 패스에서 [`ParticleSpriteShader.hlsl`](../../EngineResources/Shaders/ParticleSpriteShader.hlsl)(`SubUV` 프레임 보간 포함), `VF_MeshParticle.hlsli`, [`ParticleTrailShader.hlsl`](../../EngineResources/Shaders/ParticleTrailShader.hlsl)을 `DrawIndexedInstanced`로 그립니다.

### 3.3 `FParticleSystemEditor` & `WindowsCrashHandler` (MiniDump)
- **파티클 에디터**: [`ParticleSystemEditor.h`](../../Source/Editor/ParticleSystemEditor/ParticleSystemEditor.h)가 `WorkingCopy` 실시간 프리뷰, 재생/일시정지/스텝/배속, LOD 편집, 이미터/모듈 추가·재정렬, 그리고 키프레임·탄젠트 커브 편집기(`FParticleSystemCurveEditorPanel`)를 제공합니다.
- **MiniDump 크래시 핸들러**: [`WindowsCrashHandler.h`](../../Source/Runtime/Launch/Windows/WindowsCrashHandler.h)가 `WinMain` 시작 시 `SetUnhandledExceptionFilter`를 등록하고, 미처리 예외 발생 시 `std::atomic_flag`로 최초 스레드만 진입시켜 `<Saved>/Crashes/<ExeName>_<UTC>_<PID>_<TID>.dmp` 경로에 `DbgHelp`의 `MiniDumpWriteDump(..., MiniDumpNormal, ...)`로 덤프를 기록합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **선택 학습 전체 구현**: 발제 당시 선택 학습이었던 **Particle LOD**, **Particle Collision & Event Generator/Receiver**, **Beam Emitter**, **Ribbon Emitter**, **Curve Editor**가 모두 정식 모듈과 에디터 패널로 완성되었습니다.
- **크래시 덤프 경로 관리**: 프로젝트 로드 전후로 엔진 `Saved/Crashes`에서 프로젝트 `Saved/Crashes`로 덤프 출력 경로가 원자적으로 전환(`ActiveCrashDirectory`)되어 게임잼 빌드 환경에서도 안정적으로 `.dmp`를 수집합니다.

---

## 5. 관련 소스 경로
- [`ParticleSystem.h`](../../Source/Runtime/Particles/ParticleSystem.h), [`ParticleEmitter.h`](../../Source/Runtime/Particles/ParticleEmitter.h), [`ParticleLODLevel.h`](../../Source/Runtime/Particles/ParticleLODLevel.h) — 파티클 에셋 및 LOD 계층
- [`ParticleEmitterInstance.h`](../../Source/Runtime/Particles/ParticleEmitterInstance.h), [`ParticleMeshEmitterInstance.h`](../../Source/Runtime/Particles/ParticleMeshEmitterInstance.h), [`ParticleBeamEmitterInstance.h`](../../Source/Runtime/Particles/ParticleBeamEmitterInstance.h), [`ParticleRibbonEmitterInstance.h`](../../Source/Runtime/Particles/ParticleRibbonEmitterInstance.h) — 4종 이미터 런타임 인스턴스
- [`ParticleSystemComponent.h`](../../Source/Runtime/Components/ParticleSystemComponent.h), [`ParticleSystemSceneProxy.h`](../../Source/Runtime/Engine/ParticleSystemSceneProxy.h) — 컴포넌트 틱, LOD, 이벤트 및 렌더 프록시
- [`ParticleSpriteShader.hlsl`](../../EngineResources/Shaders/ParticleSpriteShader.hlsl), [`ParticleTrailShader.hlsl`](../../EngineResources/Shaders/ParticleTrailShader.hlsl) — 스프라이트 SubUV 및 빔/리본 트레일 셰이더
- [`ParticleSystemEditor.h`](../../Source/Editor/ParticleSystemEditor/ParticleSystemEditor.h) — 캐스케이드 스타일 파티클 & 커브 에디터
- [`WindowsCrashHandler.h`](../../Source/Runtime/Launch/Windows/WindowsCrashHandler.h) — Win32 SEH `MiniDumpWriteDump` 크래시 덤프 시스템

---
[← 이전 주차: Week 11](./week11-animation.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 13 →](./week13-dof2-physics.md)
