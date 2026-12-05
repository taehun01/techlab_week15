# 모든 스테이지 출구를 APortalActor로 단일화하고 크로스맵 원형 창은 발광 스크린으로 처리한다

`VF_00`의 `APortalActor`와 `VF_01`~`VF_05`의 `APhotoPuzzleExit`로 이원화되어 있던 스테이지 출구 구현을 **`APortalActor`** 하나로 단일화하고 `APhotoPuzzleExit`를 단계적으로 폐기한다. 같은 스테이지 내 이동(`DestinationCameraName` 지정)은 기존 실시간 원형 창 렌더링을 유지하되, 다음 스테이지로 이동하는 크로스맵 **순간이동기**(`NextMapPath` 또는 엔딩 트리거 지정)는 별도 프리뷰 텍스처나 숨겨진 디오라마 대신 **발광 스크린 + 원형 확장 트랜지션**으로 일관된 연출을 제공한다.

## Considered Options

- **`APortalActor`와 `APhotoPuzzleExit` 역할 분리 유지**: 스테이지 출구에서 **사진 배치** 절삭·리와인드 복구·원형 확장 트랜지션이 일관되게 동작하지 않고 전원·상호작용 코드가 이중 유지되므로 기각했다.
- **크로스맵 순간이동기에 다음 스테이지 사전 캡처 정적 프리뷰 PNG 표시**: 원작의 다음 구역 미리보기에 가깝지만, 스테이지 수정마다 프리뷰 PNG를 재베이크·동기화해야 하고 원근 시차가 없는 정적 이미지 관리 비용이 커 기각했다.
- **각 씬에 다음 스테이지 미니 디오라마와 `ACameraActor`를 숨겨 실시간 렌더**: 씬 데이터 중복과 렌더·유지보수 비용이 과도하므로 기각했다.

## Consequences

- `APortalActor::FindNearbyPortal` 및 `TryTeleportPlayer`는 `DestinationCameraName`이 없더라도 `NextMapPath` 또는 엔딩 트리거가 설정되어 있으면 동작하도록 확장한다.
- `VF_01`~`VF_06`의 `APhotoPuzzleExit`를 `APortalActor`로 교체하며, `VF_06` 최종 **순간이동기**는 엔딩/크레딧 화면으로 연결한다.
- [ADR 0006](0006-non-destructive-photo-capture.md)의 **순간이동기** 촬영 무시·배치 절삭·리와인드 복구 규칙이 모든 스테이지 출구에 일관되게 적용된다.
