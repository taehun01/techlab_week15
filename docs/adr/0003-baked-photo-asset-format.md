# 사진 에셋은 원근 절두체 기반 독립 JSON과 분리 PNG로 직렬화한다

모든 프리메이드 **사진 에셋**은 플레이어가 직접 찍은 사진과 동일한 원근 절두체(`VolumeInPhoto`, `PhotoToClip`) 및 카메라 시점 배치 모델을 사용하며, 기존 다리 사진의 바닥 격자 스냅·박스 볼륨 특수 분기와 시작 시 자동 지급을 제거하고 씬의 **사진 픽업**을 통해서만 획득한다. 에셋은 엔진 표준 JSON(`.kphoto`)과 분리된 PNG(썸네일, 선택적 **배경판**)로 저장하고, 반복 절삭과 이동 물리 충돌 호환을 위해 `FMeshCutSolid` 셀 데이터를 보존하되 AI·외부 생성 에셋을 위한 `MeshPath`/`CapturedMesh` 자동 폴백을 허용한다. 에디터 촬영 화각은 플레이어 조준 UI(`FrameHeightOnScreen = 0.8`)의 크롭 화각과 1:1 일치하도록 고정하고, 에셋 참조는 코어 `UAssetManager`를 확장하지 않고 게임플레이 모듈 안의 `FString` 경로와 Details 커스텀 UI로 닫아 모듈 경계를 유지한다.

## Considered Options

- **씬 내 숨겨진 세트장을 `BeginPlay`에 실시간 캡처**: 원본 구조물이 항상 레벨에 존재해야 해 레벨 간 재사용과 스튜디오 씬 분리가 어렵고 런타임 슬라이싱 비용이 발생해 기각했다.
- **픽셀 데이터까지 내장한 단일 바이너리 포맷**: 탐색기 미리보기 및 외부 이미지 리터칭이 불가능하며, 엔진 리플렉션(`FBodyInstance`, `UMaterial::SerializeMaterialReference`) 기반 직렬화를 바이너리 경로로 이중화해야 해 기각했다.
- **렌더 메시(`FStaticMeshData`)만 저장**: 비볼록 조각의 반복 절삭(`SubtractVolumeFromMeshCutSolid`)과 `Movable` 컨벡스 헐 충돌(`GetMeshCutSolidConvexHulls`)이 동작하지 않아 기각했다.
- **코어 `URenderAsset` / `UAssetManager` 정식 에셋 타입 등록**: 코어 엔진 에셋 시스템과 Content Browser에 게임플레이 전용 사진 퍼즐 의존성이 유입되므로 기각했다.
