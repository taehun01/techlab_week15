# Week 11: Let's go, move! (Animation Sequence, BlendSpace, State Machine, GPU Skinning)

## 1. 발제 목표 요약
- FBX `FbxAnimCurve` / `FbxAnimLayer` / `FbxAnimStack`에서 키프레임 애니메이션을 추출해 `UAnimSequence` / `UAnimDataModel`로 저장·재생합니다.
- **Animation Blending(`SequencePlayer`, `TwoWayBlend`, `BlendSpace1D`)**, **Animation State Machine(Any State 전환 및 크로스페이드 포함)**, **`AnimNotify`** \/ **`AnimNotifyState`** 를 구현합니다.
- **GPU Skinning**(`b0/t14` 본 행렬 버퍼 + 버텍스 셰이더 LBS)과 CPU/GPU 전환 콘솔 명령어, **Animation Sequence Viewer** 타임라인 에디터를 구현하고, 선택 학습으로 **Root Motion**을 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart TD
    FBXAnim["FBX AnimStack -> .anim.bin (UAnimSequence / UAnimDataModel)"]
    subgraph AnimGraph["UAnimInstance / UAnimGraphInstance"]
        Nodes["FAnimNode_SequencePlayer / BlendSpacePlayer / TwoWayBlend"]
        SM["FAnimNode_StateMachine<br/>(AnyState + Priority Transitions + Crossfade)"]
        Notify["AnimNotifyQueue -> UAnimNotify / AnimNotifyState"]
    end
    subgraph Skinning["Skinning & Render"]
        GPU["FSkeletalMeshObjectGPUSkin<br/>(FGpuSkinVertexFactory + VF_GpuSkin.hlsli)"]
        CPU["FSkeletalMeshObjectCPUSkin<br/>(Fallback & Picking)"]
    end

    FBXAnim --> Nodes --> SM --> Notify
    SM -->|"RefToLocal Matrix Palette"| GPU
    SM -->|"RefToLocal Matrix Palette"| CPU
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `UAnimSequence`, 포즈 보간 & Root Motion
- **트랙 구조 및 포맷**: [`AnimSequence.h`](../../Source/Runtime/Animation/AnimSequence.h)와 [`AnimDataModel.h`](../../Source/Runtime/Animation/AnimDataModel.h)가 본별 `FRawAnimSequenceTrack`(`PosKeys`, `RotKeys`, `ScaleKeys`)을 `.anim.bin`(`Magic = "ANIM"`, Version 5)으로 직렬화합니다. `GetAnimationPose`는 위치/스케일은 `Lerp`, 회전은 쿼터니언 `Slerp`로 보간해 `FCompactPose`([`BonePose.h`](../../Source/Runtime/Animation/BonePose.h))를 생성합니다.
- **Root Motion**: `ExtractRootMotion`과 `ERootMotionRootLock`(`RefPose`, `AnimFirstFrame`, `Zero`), `ERootMotionMode`를 지원하여 애니메이션 루트 본의 이동량을 추출하고 액터 이동과 동기화할 수 있습니다.

### 3.2 그래프 노드, `BlendSpace1D` & `StateMachine`
- **노드 기반 포즈 평가**: [`AnimNodeBase.h`](../../Source/Runtime/Animation/AnimNodeBase.h)의 `FAnimNode_Base`가 `Update(Context)` → `Evaluate(Output)` 2단계로 동작합니다.
  - [`AnimNode_SequencePlayer.h`](../../Source/Runtime/Animation/AnimNode_SequencePlayer.h): 단일 클립 재생.
  - [`AnimNode_TwoWayBlend.h`](../../Source/Runtime/Animation/AnimNode_TwoWayBlend.h): `FAnimationRuntime::BlendTwoPosesTogether`([`AnimationRuntime.h`](../../Source/Runtime/Animation/AnimationRuntime.h))로 두 포즈와 커브를 `Alpha` 블렌딩.
  - [`BlendSpace1D.h`](../../Source/Runtime/Animation/BlendSpace1D.h) & [`AnimNode_BlendSpacePlayer.h`](../../Source/Runtime/Animation/AnimNode_BlendSpacePlayer.h): 1D 파라미터(예: `GroundSpeed`)로 인접 샘플을 찾고, 정규화 위상(`Phase` `[0,1]`) 동기화로 발 미끄러짐 없이 Idle/Walk/Run을 연속 보간합니다.
- **State Machine ([`AnimNode_StateMachine.h`](../../Source/Runtime/Animation/AnimNode_StateMachine.h))**: `States`, 우선순위 정렬된 `Transitions`, `AnyStateTransitions`를 관리합니다. `ProcessState()`가 프레임당 최대 3회(`MaxTransitionsPerFrame`) 전환을 평가해 `FActiveBlend` 크로스페이드 스택에 누적·블렌딩합니다.

### 3.3 `AnimNotify` & GPU Skinning
- **노티파이 큐**: [`AnimNotify.h`](../../Source/Runtime/Animation/AnimNotify.h), [`AnimNotifyState.h`](../../Source/Runtime/Animation/AnimNotifyState.h), [`AnimNotifyQueue.h`](../../Source/Runtime/Animation/AnimNotifyQueue.h)가 블렌드 가중치와 함께 노티파이를 수집하고, `UAnimInstance::TriggerAnimNotifies`가 이전 프레임 활성 상태와 비교해 `NotifyBegin` / `NotifyTick` / `NotifyEnd` 및 이름 기반 이벤트를 디스패치합니다.
- **GPU Skinning ([`VF_GpuSkin.hlsli`](../../EngineResources/Shaders/VF_GpuSkin.hlsli), [`GpuSkinCommon.hlsli`](../../EngineResources/Shaders/GpuSkinCommon.hlsli))**: [`FGpuSkinVertexFactory`](../../Source/Runtime/Render/VertexFactory.h)가 불변 바인드 정점/인덱스 버퍼와 본 팔레트 `FStructuredBuffer`(`t14`), 천 버퍼(`t15`)를 바인딩해 셰이더에서 4본 LBS를 수행합니다. CPU/GPU 전환은 콘솔 명령 `r.GPUSkinning` 및 `EStatFlags::Skinning` 프로파일링으로 검증할 수 있습니다.

### 3.4 전용 에디터 (`AnimSequence`, `BlendSpace`, `AnimBlueprint`)
- [`FAnimSequenceEditor`](../../Source/Editor/AnimSequenceEditor/AnimSequenceEditor.h): 타임라인 스크러빙, 재생 속도, 노티파이 트랙 편집.
- [`FBlendSpaceEditor`](../../Source/Editor/BlendSpaceEditor/BlendSpaceEditor.h): 1D 샘플 배치 및 실시간 속도 슬라이더 프리뷰.
- [`FAnimBlueprintEditor`](../../Source/Editor/AnimBlueprintEditor/AnimBlueprintEditor.h): `ImGuiNodeEditor` 기반 포즈 그래프 & 스테이트 머신 노드 편집 후 `.animblueprint` JSON 저장 및 [`AnimBlueprintCompiler.h`](../../Source/Runtime/Animation/AnimBlueprintCompiler.h)로 런타임 [`UAnimGraphInstance`](../../Source/Runtime/Animation/AnimGraphInstance.h) 컴파일.

---

## 4. 초기 발제 대비 발전 및 변경점
- **C++ 하드코딩 `UMyAnimInstance` → 데이터 드리븐 `.animblueprint` & Lua 연동**: 초기 코드 기반 `UMyAnimInstance`에서 에디터 노드 그래프(`FAnimBlueprintEditor`)로 설계하고 `AnimBlueprintCompiler`로 컴파일하며 Lua(`LuaBindingsAnimation.cpp`)에서 변수를 제어할 수 있는 데이터 주도 애니메이션 파이프라인으로 발전했습니다.
- **정점 상수 버퍼(`b0` 128본) → `StructuredBuffer`(`t14`, 최대 256본) + `NvCloth` 연동**: 본 팔레트를 `StructuredBuffer` 슬롯 `t14`로 분리하고 천 시뮬레이션 버퍼(`t15`)와 통합했습니다.

---

## 5. 관련 소스 경로
- [`AnimSequence.h`](../../Source/Runtime/Animation/AnimSequence.h), [`AnimDataModel.h`](../../Source/Runtime/Animation/AnimDataModel.h) — 애니메이션 클립 및 루트 모션 데이터 모델
- [`BlendSpace1D.h`](../../Source/Runtime/Animation/BlendSpace1D.h), [`AnimNode_BlendSpacePlayer.h`](../../Source/Runtime/Animation/AnimNode_BlendSpacePlayer.h) — 위상 동기화 1D 블렌드 스페이스
- [`AnimNode_StateMachine.h`](../../Source/Runtime/Animation/AnimNode_StateMachine.h), [`AnimInstance.h`](../../Source/Runtime/Animation/AnimInstance.h) — 상태 머신 및 애님 인스턴스
- [`AnimGraphInstance.h`](../../Source/Runtime/Animation/AnimGraphInstance.h), [`AnimBlueprintCompiler.h`](../../Source/Runtime/Animation/AnimBlueprintCompiler.h) — 런타임 애님 그래프 및 컴파일러
- [`AnimNotify.h`](../../Source/Runtime/Animation/AnimNotify.h), [`AnimNotifyState.h`](../../Source/Runtime/Animation/AnimNotifyState.h) — 단발/구간 애님 노티파이
- [`VF_GpuSkin.hlsli`](../../EngineResources/Shaders/VF_GpuSkin.hlsli), [`GpuSkinCommon.hlsli`](../../EngineResources/Shaders/GpuSkinCommon.hlsli) — GPU 스키닝 버텍스 팩토리 셰이더
- [`AnimSequenceEditor.h`](../../Source/Editor/AnimSequenceEditor/AnimSequenceEditor.h), [`AnimBlueprintEditor.h`](../../Source/Editor/AnimBlueprintEditor/AnimBlueprintEditor.h), [`BlendSpaceEditor.h`](../../Source/Editor/BlendSpaceEditor/BlendSpaceEditor.h) — 애니메이션 에디터군

---
[← 이전 주차: Week 10+](./week10p-decal.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 12 →](./week12-particles.md)
