# Week 3: Texture and Wireframe (텍스처, 빌보드, 배치 라인, FName, RTTI)

## 1. 발제 목표 요약
- **텍스처 매핑 & UV 좌표계**, **텍스처 아틀라스(SubUV)**, **스크린 정렬 빌보드(Billboard)** 문자열 렌더링을 구현합니다.
- 모든 선분 드로우를 모으는 **배치 라인(Batch Line)** 렌더링, 인덱스 버퍼, AABB(Bounding Box) 가시화, 월드 그리드, 윈도우 리사이즈 대응을 구현합니다.
- 엔진 좌표계를 Unreal Engine 기준(**+X Forward, +Y Right, +Z Up, 왼손 좌표계**)으로 재정의하고, `EViewModeIndex` / `EEngineShowFlags`, **`FName` 문자열 풀**, **매크로 기반 RTTI**를 구축합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    subgraph EngineCore["Core Systems"]
        NamePool["FNamePool & FName<br/>(Case-insensitive Interning)"]
        RTTI["UClass / DECLARE_CLASS<br/>(KurisuHeaderTool)"]
        ShowFlags["FEngineShowFlags & EViewportMode"]
    end
    subgraph RenderBatch["Batch & Sprite Rendering"]
        LineBatch["FLineBatcher<br/>(65536 Dynamic VB)"]
        TextBatch["FTextRenderer & UFont<br/>(MSDF Font Atlas)"]
        Billboard["UBillboardComponent<br/>(BillboardShader.hlsl)"]
    end

    ShowFlags --> LineBatch
    ShowFlags --> TextBatch
    ShowFlags --> Billboard
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 `FName` 문자열 풀과 `UClass` RTTI
- **대소문자 무시 문자열 풀**: [`NamePool.h`](../../Source/Runtime/Core/NamePool.h)의 `FNamePool`이 문자열을 전역 풀에 해시 저장하고, [`NameTypes.h`](../../Source/Runtime/Core/NameTypes.h)의 `FName`은 `ComparisonIndex`와 `DisplayIndex`만 보관하여 문자열 비교를 $O(1)$ 정수 비교로 처리합니다.
- **RTTI 및 리플렉션**: 초기 `DECLARE_OBJECT` 매크로는 현재 `KurisuHeaderTool`([`ObjectMacros.h`](../../Source/Runtime/UObject/ObjectMacros.h))과 결합된 `DECLARE_CLASS` / `Cast<T>`([`Casts.h`](../../Source/Runtime/UObject/Casts.h)) 체계로 발전해 상속 계층 검사(`IsA`)와 CDO 접근을 지원합니다.

### 3.2 텍스처 로딩, 아틀라스 및 MSDF 폰트 빌보드
- **텍스처 & DDS 로더**: [`Texture2D.h`](../../Source/Runtime/Render/Texture2D.h)와 [`RenderDevice.cpp`](../../Source/Runtime/Render/RenderDevice.cpp)가 `DDSLoader` 및 `ImageLoader`([`ImageLoader.h`](../../Source/Runtime/Render/ImageLoader.h))를 통해 DDS/PNG/JPG 텍스처를 로드합니다.
- **폰트 아틀라스 & 빌보드 텍스트**: 초기 고정 격자 ASCII 아틀라스 대신 현재는 [`UFont`](../../Source/Runtime/Text/Font.h)가 JSON 글리프/커닝 데이터(`EngineResources/Fonts/*.json`)와 **MSDF(Multi-channel Signed Distance Field)** 텍스처를 로드하고, [`TextShader.hlsl`](../../EngineResources/Shaders/TextShader.hlsl)에서 `fwidth` 기반 동적 안티앨리어싱으로 선명한 3D/HUD 텍스트를 출력합니다.
- **카메라 정렬 빌보드**: [`UBillboardComponent`](../../Source/Runtime/Components/BillboardComponent.h)는 `FViewContext::BuildBillboardMatrix`로 카메라 축에 정렬된 쿼드를 생성해 [`BillboardShader.hlsl`](../../EngineResources/Shaders/BillboardShader.hlsl)(`clip(alpha - 0.5)`)로 렌더링합니다.

### 3.3 배치 라인, AABB, 인덱스 버퍼 및 좌표계
- **배치 라인 (`FLineBatcher`)**: [`LineBatcher.h`](../../Source/Runtime/Render/LineBatcher.h)의 `FLineBatcher`가 `AddLine`, `AddBox`, `AddOrientedBox`, `AddSphere`, `AddPath` 요청을 모았다가 `Flush()` 시 `65536` 정점 동적 버퍼에 업로드하여 `D3D11_PRIMITIVE_TOPOLOGY_LINELIST`로 일괄 드로우합니다. Depth Test 온/오프를 모두 지원합니다.
- **인덱스 버퍼 자동 압축**: [`RenderDevice.cpp`](../../Source/Runtime/Render/RenderDevice.cpp)의 `CreateIndexBuffer`는 최대 인덱스가 `65535` 이하이면 자동으로 `DXGI_FORMAT_R16_UINT`를 선택하고 초과 시 `R32_UINT`를 사용합니다.
- **AABB & 월드 그리드**: [`Box.h`](../../Source/Runtime/Math/Box.h) / [`Frustum.h`](../../Source/Runtime/Math/Frustum.h)의 `FAABB`가 메쉬와 컴포넌트 바운드를 표현하며, 에디터 월드 그리드는 [`GridRenderer.h`](../../Source/Editor/Rendering/GridRenderer.h)와 `GridShaderBatch.hlsl`로 렌더링되고 간격/설정이 `editor.ini`([`ConfigFile.h`](../../Source/Runtime/Core/ConfigFile.h))에 저장됩니다.
- **뷰 모드 & Show Flags**: [`ShowFlags.h`](../../Source/Runtime/Render/ShowFlags.h)의 `FEngineShowFlags`와 [`EditorViewportClient.h`](../../Source/Editor/Viewports/EditorViewportClient.h)의 `EViewportMode`(`Solid`, `Wireframe`, `SceneDepth`, `WorldNormal`, `LightCulling`, `Cascade`, `Unlit`)가 파이프라인과 에디터 툴바를 제어합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **고정 ASCII 비트맵 → MSDF 폰트 아틀라스**: 확대 시 깨짐이 있던 단일 ASCII 아틀라스는 커닝·다국어(한글 포함)를 지원하는 MSDF 폰트 아틀라스로 대체되었습니다.
- **인라인 UUID 렌더 → 컴포넌트 & 에디터 패스 분리**: 오브젝트 위 텍스트 표시는 런타임용 [`UTextRenderComponent`](../../Source/Runtime/Components/TextRenderComponent.h)와 에디터 오버레이(`"EditorUUID"` 패스)로 분리되었습니다.
- **텍스처 아틀라스 확장**: 빌보드/폰트 외에 4K `ShadowDepthAtlas`(`FQuadTree` 패킹)와 파티클 `SubUV` 아틀라스 보간(`ParticleSpriteShader.hlsl`)으로 개념이 확장되었습니다.

---

## 5. 관련 소스 경로
- [`NameTypes.h`](../../Source/Runtime/Core/NameTypes.h), [`NamePool.h`](../../Source/Runtime/Core/NamePool.h) — 대소문자 무시 `FName` 풀 시스템
- [`LineBatcher.h`](../../Source/Runtime/Render/LineBatcher.h), [`TriangleBatcher.h`](../../Source/Runtime/Render/TriangleBatcher.h) — 동적 배치 라인/트라이앵글 렌더러
- [`Font.h`](../../Source/Runtime/Text/Font.h), [`TextShader.hlsl`](../../EngineResources/Shaders/TextShader.hlsl) — MSDF 폰트 아틀라스 및 셰이더
- [`BillboardComponent.h`](../../Source/Runtime/Components/BillboardComponent.h), [`BillboardShader.hlsl`](../../EngineResources/Shaders/BillboardShader.hlsl) — 스크린 정렬 빌보드
- [`ShowFlags.h`](../../Source/Runtime/Render/ShowFlags.h), [`GridRenderer.h`](../../Source/Editor/Rendering/GridRenderer.h) — ShowFlags 및 에디터 그리드 렌더러
- [`Swapchain.cpp`](../../Source/Runtime/Render/Swapchain.cpp) — 윈도우 리사이즈 시 버퍼/뷰포트 재구성

---
[← 이전 주차: Week 2](./week02-2d-to-3d.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 4 →](./week04-obj-staticmesh-viewport.md)
