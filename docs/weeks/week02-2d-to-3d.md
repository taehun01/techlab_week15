# Week 2: 2D World to 3D World (3D 수학, 피킹, 기즈모, 씬 직렬화, UObject)

## 1. 발제 목표 요약
- 2D 화면을 3D 공간으로 확장하며 **Model → View → Projection(MVP)** 변환 파이프라인을 구축합니다.
- 3D 수학 라이브러리(`FVector`, `FVector4`, `FMatrix`), 3인칭/자유 시점 카메라(WASD + 우클릭 회전), **마우스 피킹(Deprojection)**, **3D 기즈모(Translation/Rotation/Scale)**, **JSON `.scene` 직렬화**를 구현합니다.
- `UObject` 최상위 기반 클래스, ImGui 콘솔(`UE_LOG` / `KRS_LOG`)과 Stat 창, UE 스타일 컨테이너(`TArray`, `TMap`, `TSet`, `FString`)로 엔진 코어의 초석을 다집니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

Week 2에서 시작한 코어·수학·에디터 인터랙션 구조는 현재 세 개의 핵심 계층으로 체계화되어 있습니다.

```mermaid
flowchart TD
    subgraph Core["Core & UObject Layer"]
        Math["Source/Runtime/Math<br/>(FVector, FMatrix, FQuat, FTransform, SSE)"]
        Cont["Source/Runtime/Containers<br/>(TArray, TMap, TSet, TSparseArray)"]
        UObj["Source/Runtime/UObject<br/>(UObjectBase, UObject, UClass, TWeakObjectPtr)"]
    end
    subgraph Editor["Editor Interaction"]
        VP["FEditorViewportClient<br/>(DeprojectScreenToWorld)"]
        Gizmo["FGizmo<br/>(Location / Rotation / Scale)"]
        Sel["FEditorSelection & FEditorUndoHistory"]
    end
    subgraph Persist["Serialization"]
        Archive["FStructuredArchive & FJsonArchive"]
    end

    Math --> UObj
    Cont --> UObj
    UObj --> Archive
    VP --> Gizmo
    VP --> Sel
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 3D 수학 라이브러리 및 SSE 가속
- **기본 수학 타입**: [`Vector.h`](../../Source/Runtime/Math/Vector.h), [`Vector4.h`](../../Source/Runtime/Math/Vector4.h), [`Matrix.h`](../../Source/Runtime/Math/Matrix.h), [`Quat.h`](../../Source/Runtime/Math/Quat.h), [`Rotator.h`](../../Source/Runtime/Math/Rotator.h), [`Transform.h`](../../Source/Runtime/Math/Transform.h)로 구성된 왼손 좌표계 기반 3D 수학 체계를 갖추고 있습니다.
- **SIMD 가속**: [`VectorRegister_SSE.h`](../../Source/Runtime/Math/VectorRegister_SSE.h)와 [`MatrixRegister.h`](../../Source/Runtime/Math/MatrixRegister.h)는 `__m128` 레지스터와 SSE4.1 `_mm_dp_ps`, Newton-Raphson `rsqrt` 정규화 등을 제공해 행렬 변환과 충돌 교차 연산을 가속합니다.

### 3.2 `UObject`, 컨테이너 및 로깅·메모리 통계
- **UE 스타일 컨테이너**: [`Containers.h`](../../Source/Runtime/Containers/Containers.h) 아래 [`Array.h`](../../Source/Runtime/Containers/Array.h), [`Map.h`](../../Source/Runtime/Containers/Map.h), [`Set.h`](../../Source/Runtime/Containers/Set.h), [`Queue.h`](../../Source/Runtime/Containers/Queue.h), [`SparseArray.h`](../../Source/Runtime/Containers/SparseArray.h), [`StringView.h`](../../Source/Runtime/Containers/StringView.h)를 구현했습니다.
- **`UObject` 메모리 추적**: [`Object.h`](../../Source/Runtime/UObject/Object.h)의 `UObject`는 `operator new`/`delete` 오버로드를 통해 [`FEngineStatics`](../../Source/Runtime/Core/EngineStatics.h)의 `TotalAllocationBytes`와 `TotalAllocationCount`를 실시간 집계합니다.
- **콘솔 & 로그 패널**: [`EngineLog.h`](../../Source/Runtime/Core/EngineLog.h)의 `KRS_LOG` 매크로 출력은 [`OutputLogPanel.h`](../../Source/Editor/OutputLog/OutputLogPanel.h)에 수집되며, [`StatOverlay.h`](../../Source/Runtime/Core/StatOverlay.h)가 FPS·메모리·프로파일 통계를 화면에 표시합니다.

### 3.3 3D 피킹, 기즈모 및 Undo
- **화면-월드 역투영**: [`EditorViewportClient.h`](../../Source/Editor/Viewports/EditorViewportClient.h)의 `DeprojectScreenToWorld`가 마우스 스크린 좌표를 월드 공간 `FRay`로 변환하고, `UpdateGizmoAndPicking`이 기즈모 축 히트 여부를 우선 검사한 뒤 씬 프리미티브 피킹을 수행합니다.
- **기즈모 시스템**: [`Gizmo.h`](../../Source/Editor/Gizmo/Gizmo.h)의 `FGizmo`는 `EGizmoMode`(`Location`, `Rotation`, `Scale`, `Select`)와 `EGizmoSpace`(`Local`, `World`) 전환, 그리드 스냅, 축별 드래그를 지원하며 [`GizmoRenderer.h`](../../Source/Editor/Gizmo/GizmoRenderer.h)로 렌더링합니다. 드래그 결과는 [`FEditorUndoHistory`](../../Source/Editor/KurisuEd/EditorUndo.h)의 `FActorUndoSnapshot`으로 기록되어 Ctrl+Z/Y 되돌리기를 지원합니다.

### 3.4 씬 직렬화 (`FStructuredArchive` & `FJsonArchive`)
- [`Archive.h`](../../Source/Runtime/Serialization/Archive.h)와 [`StructuredArchive.h`](../../Source/Runtime/Serialization/StructuredArchive.h)가 직렬화 추상 계층을 제공하며, [`JsonArchive.h`](../../Source/Runtime/Serialization/JsonArchive.h)의 `FJsonArchive::SaveWorld` / `LoadWorld`가 리플렉션 프로퍼티(`UStruct::SerializeTaggedProperties`)를 순회해 `.scene` JSON 파일로 저장 및 복원합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **컴포넌트 직접 배치 → Actor 계층**: Week 2에서는 `USceneComponent` → `UPrimitiveComponent` → `UCubeComp` / `USphereComp`를 월드에 직접 배치했으나, Week 6 이후 `AActor` + `UActorComponent` 모델로 개편되었고 기본 도형들은 `UStaticMeshComponent`와 에셋 기반으로 통합되었습니다.
- **리플렉션 및 직렬화 고도화**: 수동 JSON 키 파싱 대신 `KurisuHeaderTool`이 생성한 `UPROPERTY` 메타데이터와 `FStructuredArchive` 포맷터를 통해 모든 액터·컴포넌트를 범용 직렬화합니다.
- **하이라이트 방식**: 초기 Vertex Shader 하이라이트는 스텐실 마스킹 기반 2패스 아웃라인(`Outline_Mask` / `Outline_Draw`, [`OutLineRenderer.h`](../../Source/Editor/Rendering/OutLineRenderer.h))으로 고도화되었습니다.

---

## 5. 관련 소스 경로
- [`Vector.h`](../../Source/Runtime/Math/Vector.h), [`Matrix.h`](../../Source/Runtime/Math/Matrix.h), [`VectorRegister_SSE.h`](../../Source/Runtime/Math/VectorRegister_SSE.h) — 3D 수학 및 SSE SIMD 연산
- [`Object.h`](../../Source/Runtime/UObject/Object.h), [`EngineStatics.h`](../../Source/Runtime/Core/EngineStatics.h) — `UObject` 기반 클래스 및 메모리 할당 통계
- [`Array.h`](../../Source/Runtime/Containers/Array.h), [`Map.h`](../../Source/Runtime/Containers/Map.h) — 엔진 커스텀 컨테이너
- [`EditorViewportClient.h`](../../Source/Editor/Viewports/EditorViewportClient.h) — 역투영 피킹 및 카메라 제어
- [`Gizmo.h`](../../Source/Editor/Gizmo/Gizmo.h), [`GizmoRenderer.h`](../../Source/Editor/Gizmo/GizmoRenderer.h) — 3D 트랜스폼 기즈모 로직 및 렌더링
- [`JsonArchive.h`](../../Source/Runtime/Serialization/JsonArchive.h), [`StructuredArchive.h`](../../Source/Runtime/Serialization/StructuredArchive.h) — `.scene` JSON 직렬화 시스템

---
[← 이전 주차: Week 1](./week01-intro.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 3 →](./week03-texture-and-wireframe.md)
