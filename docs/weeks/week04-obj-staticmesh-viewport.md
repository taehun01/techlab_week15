# Week 4: OBJ Import, StaticMesh & Multi-Viewport

## 1. 발제 목표 요약
- **Wavefront OBJ/MTL 파싱**과 중간(`Raw`) → 쿠킹(`Cooked`) 데이터 변환 파이프라인을 구축합니다.
- 다중 재질 섹션(Multiple Material Section)을 지원하는 `UStaticMesh` / `UStaticMeshComponent`와 `TObjectIterator<T>` 기반 에셋 조회를 구현합니다.
- `SWindow` / `SSplitter`와 `FViewportClient` 구조로 **4분할 다중 뷰포트(Perspective + Top/Front/Right 등 Orthographic)** 및 `editor.ini` 레이아웃 저장·복원을 구현합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    OBJ["OBJ / MTL File"] --> Parse["FObjImporter::ParseObj & ParseMaterial"]
    Parse -->|"Coords: RH Y-Up -> LH Z-Up<br/>Fan Winding Flip + V Flip"| Cook["FStaticMeshData<br/>(Vertices, Indices, Sections, BVH)"]
    Cook -->|"Cache Miss Save"| Bin[".obj.bin Cache (FStaticMeshBake)"]
    Bin -->|"Cache Hit Load"| AssetMgr["UAssetManager::LoadObjStaticMesh"]
    Cook --> AssetMgr
    AssetMgr --> Mesh["UStaticMesh -> UStaticMeshComponent"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 Wavefront OBJ 임포터 및 바이너리 베이크
- **임포트 파이프라인**: [`ObjImporter.h`](../../Source/Runtime/Asset/ObjImporter/ObjImporter.h)의 `FObjImporter::LoadStaticMeshData`가 다음 순서로 동작합니다.
  1. [`FPaths::MeshCacheFile`](../../Source/Runtime/Core/Misc/Paths.h) 경로에 `.obj.bin` 캐시가 존재하면 [`FStaticMeshBake::ReadBaked`](../../Source/Runtime/Asset/ObjImporter/StaticMeshBake.h)로 즉시 로드합니다.
  2. 캐시 미스 시 `ParseObj`(`v`, `vt`, `vn`, `f`, `usemtl`, `mtllib`)와 `ParseMaterial`(`newmtl`, `Kd`, `map_Kd`, `d`, `map_bump`)을 수행합니다([`ObjInfo.h`](../../Source/Runtime/Asset/ObjImporter/ObjInfo.h)).
  3. `Cook` 단계에서 `TMap<FObjIndex, int32, FObjIndexHash>`로 정점을 중복 제거하고, OBJ 오른손 Y-Up 좌표를 엔진 왼손 +X Forward/+Z Up 좌표계(`ToEngine`)로 변환, `V` 좌표 반전(`1.0f - UV.Y`), 시계방향(CW) 와인딩 변환 `(0, k+1, k)`, AABB 및 피킹/데칼용 가속 구조(`TriangleBVH`, `OBBTree`)를 생성한 뒤 `.obj.bin`으로 저장합니다.
- **에셋 관리**: [`UAssetManager`](../../Source/Runtime/Asset/AssetManager.h)가 `UStaticMesh`, `UTexture2D`, `UMaterial`의 캐싱과 참조 수명을 중앙 관리하며 [`UObjectHash.h`](../../Source/Runtime/UObject/UObjectHash.h)가 `TObjectIterator<T>` 순회를 제공합니다.

### 3.2 `UStaticMesh`, 다중 섹션 및 전용 에디터
- **메쉬 & 머티리얼 슬롯**: [`Mesh.h`](../../Source/Runtime/Render/Mesh.h)와 [`StaticMeshData.h`](../../Source/Runtime/Render/StaticMeshData.h)는 섹션(`FMeshSection`)별 인덱스 오프셋과 머티리얼 슬롯을 보관하며, [`UStaticMeshComponent`](../../Source/Runtime/Components/StaticMeshComponent.h)는 인스턴스별 머티리얼 오버라이드(`OverrideMaterials`)를 지원합니다.
- **StaticMesh & Material Editor**: [`FStaticMeshEditor`](../../Source/Editor/StaticMeshEditor/StaticMeshEditor.h)와 [`FMaterialEditor`](../../Source/Editor/MaterialEditor/MaterialEditor.h)가 에셋의 지오메트리·콜리전·머티리얼 슬롯을 독립 프리뷰 씬(`FPreviewScene`)에서 편집합니다.

### 3.3 다중 뷰포트 & 스플리터 레이아웃
- **레이아웃 엔진**: [`LevelViewportLayout.h`](../../Source/Editor/LevelViewportLayout.h)가 `ELayoutMode`(`Single`, `QuadSplit`, `TwoPanes`, `ThreePanes*`, `FourPanes*`)와 `FSplitRatio`를 기반으로 `ComputeLayoutRects`, `ComputeLayoutSplitters`, `ApplySplitterDrag`를 계산하고 `editor.ini`에 영속화합니다.
- **뷰포트 클라이언트**: [`FViewportsPanel`](../../Source/Editor/Viewports/ViewportsPanel.h)이 최대 4개의 [`FLevelEditorViewportClient`](../../Source/Editor/Viewports/LevelEditorViewport.h)를 관리합니다. 각 클라이언트는 독립된 `ELevelViewportType`(`Perspective`, `Top`, `Front`, `Right`, `Bottom`, `Left`, `Back`), `FSceneViewTargets` 렌더 타겟, `EViewportMode`, ShowFlags를 소유하며 `FSceneRenderer`를 통해 동시 렌더링됩니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **정적 매니저 → 통합 에셋 매니저 & 바이너리 캐시**: Week 4의 `FObjManager` 정적 맵은 [`UAssetManager`](../../Source/Runtime/Asset/AssetManager.h)로 통합되었고, 매 실행 시 텍스트 OBJ를 파싱하는 병목을 없애기 위해 `.obj.bin` 바이너리 캐싱이 추가되었습니다.
- **고정 `StaticMeshShader.hlsl` → VertexFactory + `UberLit.hlsl`**: 단순 `FVertexPNCT` 전용 셰이더는 탄젠트·멀티 UV·라이팅·스태틱 배칭을 지원하는 `FLocalVertexFactory` 및 `UberLit.hlsl` 파이프라인으로 확장되었습니다.
- **뷰포트 레이아웃 확장**: 4분할 고정 스플리터에서 1/2/3/4분할 프리셋과 임베디드 PIE 뷰포트 전환을 지원하는 `ELayoutMode`로 발전했습니다.

---

## 5. 관련 소스 경로
- [`ObjImporter.h`](../../Source/Runtime/Asset/ObjImporter/ObjImporter.h), [`ObjInfo.h`](../../Source/Runtime/Asset/ObjImporter/ObjInfo.h), [`StaticMeshBake.h`](../../Source/Runtime/Asset/ObjImporter/StaticMeshBake.h) — OBJ/MTL 파싱 및 바이너리 베이크
- [`AssetManager.h`](../../Source/Runtime/Asset/AssetManager.h) — 정적 메시/텍스처/머티리얼 통합 로더
- [`Mesh.h`](../../Source/Runtime/Render/Mesh.h), [`StaticMeshData.h`](../../Source/Runtime/Render/StaticMeshData.h) — 섹션 기반 `UStaticMesh` 및 CPU/GPU 데이터
- [`StaticMeshComponent.h`](../../Source/Runtime/Components/StaticMeshComponent.h) — 씬 배치 및 머티리얼 오버라이드 컴포넌트
- [`LevelViewportLayout.h`](../../Source/Editor/LevelViewportLayout.h), [`ViewportsPanel.h`](../../Source/Editor/Viewports/ViewportsPanel.h) — 다중 뷰포트 레이아웃 및 스플리터
- [`EditorViewportClient.h`](../../Source/Editor/Viewports/EditorViewportClient.h), [`LevelEditorViewport.h`](../../Source/Editor/Viewports/LevelEditorViewport.h) — Perspective/Orthographic 뷰포트 클라이언트

---
[← 이전 주차: Week 3](./week03-texture-and-wireframe.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 5 →](./week05-brute-force-optimization.md)
