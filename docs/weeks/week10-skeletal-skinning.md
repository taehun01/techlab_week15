# Week 10: More Than Just Weight (FBX Importer, Skeleton, Skinning & Viewer)

## 1. 발제 목표 요약
- **Autodesk FBX SDK**를 엔진에 통합하여 FBX 씬, 메시, 본 계층(Skeleton), 스킨 가중치(Bone & Weight), 머티리얼(BaseColor, Normal)을 임포트합니다.
- `USkinnedMeshComponent` → `USkeletalMeshComponent` 계층과 Reference Pose(T-Pose) **CPU Skinning**을 구현하고 `SkeletalMesh` ShowFlag를 연동합니다.
- 에디터 내부 창으로 동작하는 **SkeletalMesh Viewer**(**Editor**)와 본 계층 트리, 선택 본 기즈모 제어, 그리고 선택 학습인 **FBX StaticMesh 임포트 & 바이너리 베이크**(**`.fbx.bin`**)를 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    FBX["FBX File (.fbx)"] --> Importer["FFbxImporter (Editor/Asset/FbxImporter)<br/>(Z-Up LH Normalize, Triangulate, Bone <= 256)"]
    Importer --> Bake["FFbxMeshBake (.fbx.bin v6)"]
    Bake --> Asset["USkeletalMesh / FSkeletalMeshData<br/>& .skeletalmesh Document"]
    Asset --> Comp["USkeletalMeshComponent"]
    Comp -->|"bUseGPUSkinning = false"| CPU["FSkeletalMeshObjectCPUSkin<br/>(FLocalVertexFactory + ParallelForChunks)"]
    Comp -->|"bUseGPUSkinning = true"| GPU["FSkeletalMeshObjectGPUSkin<br/>(FGpuSkinVertexFactory + t14 BonePalette)"]
    Asset --> Viewer["FSkeletalMeshEditor<br/>(Bone Tree + Gizmo + Cloth Paint)"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 FBX 임포트 & `.fbx.bin` 바이너리 베이크
- **좌표계 정규화 & 임포트**: [`FbxImporter.h`](../../Source/Editor/Asset/FbxImporter/FbxImporter.h)의 `FFbxImporter`가 `FbxManager`/`FbxScene`을 열어 축을 Kurisu 표준(`+Z Up, +X Forward, 왼손 좌표계`), 단위를 `cm`로 변환하고 삼각화를 수행합니다.
- **본 계층 & 스킨 가중치**: `ReadSkeletonData()`가 최대 256개 본의 `FBoneInfo`(`LocalBindPose`, `InverseBindPose`)를 추출하고 정점당 최대 4개 본 인덱스·가중치를 정규화합니다. StaticMesh 임포트도 함께 지원합니다.
- **바이너리 베이크**: [`FbxMeshBake.h`](../../Source/Runtime/Asset/FbxImporter/FbxMeshBake.h)가 `Magic = 0x58424648("HFBX")`, Version 6 포맷으로 `.fbx.bin`을 저장해 재실행 시 FBX SDK 파싱 없이 고속 로딩하며, [`SkeletalMeshAssetFile.h`](../../Source/Runtime/Asset/SkeletalMeshAssetFile.h)가 본 메쉬·PhysicsAsset·NvCloth·머티리얼 슬롯을 묶은 `.skeletalmesh` 문서를 관리합니다.

### 3.2 `USkeletalMeshComponent` & 스키닝 오브젝트
- **데이터 모델**: [`SkeletalMesh.h`](../../Source/Runtime/Render/SkeletalMesh.h)와 [`SkeletalMeshData.h`](../../Source/Runtime/Render/SkeletalMeshData.h)가 바인드 정점, 스킨 웨이트, 섹션, 머티리얼 슬롯, 본 정보, 바인드 AABB를 보유합니다.
- **CPU Skinning (`FSkeletalMeshObjectCPUSkin`)**: [`SkeletalMeshObject.h`](../../Source/Runtime/Render/SkeletalMeshObject.h)에 구현되어 있으며 `RefToLocal[i] = Bones[i].InverseBindPose * ComponentSpaceTransforms[i]` 팔레트를 계산한 뒤 `Tasks::ParallelForChunks`로 병렬 Linear Blend Skinning(위치 + 여인수 행렬 기반 노멀/탄젠트 변환 + 옵션 본 웨이트 히트맵)을 수행해 동적 `FinalVertexBuffer`에 업로드합니다.
- **런타임 전환 및 레이 피킹**: Week 11에 GPU Skinning(`FSkeletalMeshObjectGPUSkin`)이 추가된 이후에도 CPU Skinning 경로는 콘솔 명령 `r.GPUSkinning 0` 전환 및 레이 트레이싱 피킹(`GetCPUSkinnedVertices` 지연 평가)에 그대로 활용됩니다.

### 3.3 `FSkeletalMeshEditor` (SkeletalMesh Viewer)
- [`SkeletalMeshEditor.h`](../../Source/Editor/SkeletalMeshEditor/SkeletalMeshEditor.h)가 `FAssetEditor`와 [`FSkeletalPreviewEditor`](../../Source/Editor/SkeletalPreviewEditor/SkeletalPreviewEditor.h)를 기반으로 독립 프리뷰 뷰포트를 제공합니다.
- 본 계층 트리(`FBoneHierarchyPanel`), 선택 본 기즈모 조작(레퍼런스/애니메이션 포즈 오프셋 편집), 본 가중치 시각화, 그리고 Week 13에 추가된 천 시뮬레이션 페인팅 도구(`FClothPaintTool`)를 통합 제공합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **CPU 전용 스키닝 → CPU/GPU 이중 백엔드**: Week 10의 CPU Skinning 구현 위에 Week 11의 `FGpuSkinVertexFactory` GPU Skinning과 Week 13의 `NvCloth` 정점 오버라이드가 통합되어, 동일한 `FSkeletalMeshObject` 추상화 아래서 동작합니다.
- **에디터 통합 확장**: 초기 본 트리 + 기즈모 뷰어에서 머티리얼 슬롯 바인딩, `PhysicsAsset` 연동, Cloth Paint 툴까지 갖춘 종합 스켈레탈 에셋 에디터로 발전했습니다.

---

## 5. 관련 소스 경로
- [`FbxImporter.h`](../../Source/Editor/Asset/FbxImporter/FbxImporter.h) — FBX SDK 메시·스켈레톤·애니메이션 임포터
- [`FbxMeshBake.h`](../../Source/Runtime/Asset/FbxImporter/FbxMeshBake.h), [`SkeletalMeshAssetFile.h`](../../Source/Runtime/Asset/SkeletalMeshAssetFile.h) — `.fbx.bin` 바이너리 캐시 및 `.skeletalmesh` 에셋 직렬화
- [`SkeletalMesh.h`](../../Source/Runtime/Render/SkeletalMesh.h), [`SkeletalMeshData.h`](../../Source/Runtime/Render/SkeletalMeshData.h) — 스켈레탈 메시 리소스 구조
- [`SkeletalMeshObject.h`](../../Source/Runtime/Render/SkeletalMeshObject.h), [`SkeletalMeshComponent.h`](../../Source/Runtime/Components/SkeletalMeshComponent.h) — CPU/GPU 스키닝 오브젝트 및 컴포넌트
- [`SkeletalMeshEditor.h`](../../Source/Editor/SkeletalMeshEditor/SkeletalMeshEditor.h) — 본 계층·기즈모·Cloth Paint 에디터

---
[← 이전 주차: Week 9+](./week09p-light-camera-action.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 10+ →](./week10p-decal.md)
