# Week 5: Brute Force Competition (대규모 씬 최적화 & 프로파일링)

## 1. 발제 목표 요약
- **5만 개(50×50×20) `UStaticMeshComponent`** 환경에서 `DrawIndexedInstanced` 사용 없이 실시간으로 **렌더링 FPS**와 **마우스 피킹(ms)** 성능을 극대화합니다.
- **공간 분할(BVH / Octree)**, **Frustum Culling**, **SIMD**, **Render State 정렬**, **RAII 기반 사이클 프로파일링**(**`FScopeCycleCounter`**)을 적용하고 정량적으로 측정합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

대규모 씬에서의 컬링, 피킹, 병렬 패킷 수집, 드로우 배칭, 프로파일링 파이프라인은 현재 엔진 코어에 그대로 내장되어 있습니다.

```mermaid
flowchart LR
    Scene["FScene (BVH of PrimitiveSceneProxies)"] -->|"6-Plane Bitmask Cull"| Visible["VisibleProxies"]
    Visible -->|"Tasks::ParallelForChunks"| Gather["FStaticDrawGroup (Material, Mesh)<br/>& FRenderQueue"]
    Gather -->|"BindConstantBufferRange (256B Slot)"| Draw["FRenderer::DrawMeshes<br/>(Sorted by Material, Mesh)"]
    Ray["Mouse Ray (FPreparedRay)"] -->|"Top-4 Level Prefetch + SIMD AABB"| BVHTrace["Scene.BVH.TraceClosest"]
    BVHTrace -->|"Two-Level TriangleBVH"| TriHit["SIMD Moller-Trumbore"]
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 SAH 기반 64바이트 정렬 BVH & 6-평면 비트마스크 컬링
- **캐시 친화적 BVH (`TBVH<T>`)**: [`BVH.h`](../../Source/Runtime/Math/BVH.h)의 `TBVH<T>`는 `alignas(64) FNode` 구조체를 사용하며, 16-bin SAH(`FindBestSplit`)로 트리를 구축하고 동적 오브젝트 이동 시 전체 재구축 대신 `Refit()`을 호출합니다([`Scene.cpp`](../../Source/Runtime/Engine/Scene.cpp)).
- **계층적 Frustum Culling (`QueryCull`)**: [`Frustum.h`](../../Source/Runtime/Math/Frustum.h)의 `ClassifyBoxInFrustum`은 6개 절두체 평면 비트마스크(`FrustumAllPlanesMask = 0x3F`)를 자식 노드로 전파합니다. 부모 노드가 특정 평면 안쪽에 완전히 포함되면 자식에서는 해당 평면 검사를 생략하며, 완전히 포함된 서브트리는 추가 테스트 없이 일괄 수집합니다.

### 3.2 2단계 BVH + SIMD 레이 피킹
- **Scene-Level BVH 추적**: [`World.cpp`](../../Source/Runtime/Engine/World.cpp)의 `LineTraceSingle`은 `Scene.BVH.TraceClosest`를 호출하며, 상위 4레벨(`PrefetchLevels = 4`)에서 `_mm_prefetch`로 자식 노드를 프리페치하고 SIMD `RayIntersectsAABBInterval`로 가까운 자식부터 탐색합니다.
- **Mesh-Level TriangleBVH + SIMD Möller–Trumbore**: [`Ray.cpp`](../../Source/Runtime/Collision/Ray.cpp)의 `RayIntersectsMesh`는 `FPreparedRay`(역방향 벡터 등 사전 계산)로 로컬 레이를 만든 뒤 `FStaticMeshData::TriangleBVH`를 순회하고 `RayIntersectsTriangleEdges`에서 SSE 벡터 연산으로 삼각형 교차를 판정합니다.

### 3.3 병렬 패킷 수집, 상태 정렬 & 상수 버퍼 오프셋팅
- **워커 스레드 팬아웃**: [`SceneRenderer.cpp`](../../Source/Runtime/Render/SceneRenderer.cpp)의 `GatherRenderPackets`는 `Tasks::ParallelForChunks`([`TaskPool.h`](../../Source/Runtime/Core/Async/TaskPool.h))로 가시 프록시를 병렬 처리합니다.
- **정렬 및 상태 전환 최소화**: 불투명 스태틱 메시는 `(Material, Mesh)` 키로 `FStaticDrawGroup`에 그룹화되어(`FMeshPassProcessor::Build`) 버텍스/인덱스 버퍼와 PSO·머티리얼 바인딩 변경을 최소화합니다.
- **D3D11.1 상수 버퍼 오프셋 바인딩**: [`RenderDevice.cpp`](../../Source/Runtime/Render/RenderDevice.cpp)와 [`Renderer.cpp`](../../Source/Runtime/Render/Renderer.cpp)는 256바이트 정렬된 `PerObjectSlotCB`에 여러 오브젝트 행렬을 한 번에 업로드하고 `VSSetConstantBuffers1`(`BindConstantBufferRange`)로 오프셋만 바꿔 `Map/Unmap` 호출을 대폭 줄입니다.

### 3.4 RAII 프로파일러 & GPU 타이머
- **CPU 사이클 카운터**: [`LightweightStats.h`](../../Source/Runtime/Core/Stats/LightweightStats.h)의 `FScopeCycleCounter`, `SCOPE_CYCLE_COUNTER`, `FStatRegistry`(120프레임 슬라이딩 윈도우), [`EditorStats.h`](../../Source/Runtime/Core/Stats/EditorStats.h)의 `STAT_PickingTime`이 피킹 및 패스별 ms를 집계합니다.
- **실시간 GPU 프로파일러**: [`RealtimeGPUProfiler.h`](../../Source/Runtime/Render/RealtimeGPUProfiler.h)가 D3D11 Timestamp Query로 패스별 GPU 소요 시간을 측정하며 `stat profile` 콘솔 명령으로 오버레이 출력합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- Week 5 대회 당시의 정적 Octree/단일 스레드 컬링 실험은 모든 렌더러·피킹·파티클 스윕이 공유하는 범용 `TBVH<T>`(`Scene.BVH` + `FStaticMeshData::TriangleBVH`)와 `FTaskPool` 멀티스레드 패킷 수집 구조로 진화했습니다.
- 대회 규정상 금지되었던 `DrawIndexedInstanced`는 이후 파티클 인스턴싱(`MeshParticle`, `SpriteParticle`) 등 실제 대량 인스턴스 렌더링 경로에는 선택적으로 도입되었으며, 일반 스태틱 메시는 `FStaticDrawGroup` + `VSSetConstantBuffers1` 조합을 유지하고 있습니다.

---

## 5. 관련 소스 경로
- [`BVH.h`](../../Source/Runtime/Math/BVH.h) — SAH 16-bin 64B 정렬 범용 BVH(`QueryCull`, `TraceClosest`)
- [`Frustum.h`](../../Source/Runtime/Math/Frustum.h) — 6-평면 비트마스크 프러스텀 컬링
- [`Ray.h`](../../Source/Runtime/Collision/Ray.h), [`Ray.cpp`](../../Source/Runtime/Collision/Ray.cpp) — `FPreparedRay` 및 SIMD 삼각형/메시 교차
- [`Scene.cpp`](../../Source/Runtime/Engine/Scene.cpp) — 프록시 Dirty 관리 및 BVH `Build`/`Refit`
- [`RenderPacket.h`](../../Source/Runtime/Render/RenderPacket.h), [`MeshPassProcessor.cpp`](../../Source/Runtime/Render/MeshPassProcessor.cpp) — 병렬 패킷 수집 및 `(Material, Mesh)` 배칭
- [`LightweightStats.h`](../../Source/Runtime/Core/Stats/LightweightStats.h), [`RealtimeGPUProfiler.h`](../../Source/Runtime/Render/RealtimeGPUProfiler.h) — CPU/GPU RAII 프로파일러

---
[← 이전 주차: Week 4](./week04-obj-staticmesh-viewport.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 6 →](./week06-editor-and-pie.md)
