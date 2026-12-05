# 런타임 사진 촬영은 원본을 절삭하지 않고 비파괴로 복제한다

Viewfinder 원작 규칙과 `GLOSSARY.md`의 **촬영 대상**·**절삭 대상** 분리에 맞춰, 런타임 **사진 촬영**(즉석 카메라, 고정 카메라 스탠드, 스튜디오 픽업)은 월드의 원본 메시와 충돌을 절삭하지 않고 촬영 볼륨과의 교집합 조각 및 복제 대상 액터(`AStaticMeshActor`, `APhotoPuzzleBattery`, `APhotoPowerPad`, `APhotoTVActor`)만 비파괴로 추출한다. 순간이동기(`APortalActor`)는 촬영 시 자르거나 복제하지 않고 무시하며, 월드 메시와 순간이동기의 절삭은 **사진 배치** 시점에만 수행한다.

깨끗한 **배경판** 텍스처는 기존의 1프레임 지연 메인 뷰 재캡처 대신, 촬영 시점 그대로 오프스크린 `FSceneRenderer` 1패스를 실행하는 공통 헬퍼로 렌더링하되 촬영된 전경 플랫폼과 복제 액터 원본을 RAII 스코프로 임시 숨김 후 즉시 복원한다. 즉석 카메라와 `CaptureOffscreenPhotoSlot`(고정 카메라 스탠드·스튜디오 픽업)이 이 헬퍼를 공유한다. 촬영은 월드 지형을 바꾸지 않지만 필름과 보유 사진 상태를 변경하므로 `EPhotoRewindAction::Capture` **리와인드 마커**를 유지한다(`CutTargets`/`CutPortals`는 비움). 지원 불가 메시·`HasDebugPhotoCut` 실패 중단, 보호 오브젝트 보호막 연출(`TriggerBlockedEffect`), 빈 사진 허용 규칙은 기존 그대로 유지한다.

## Considered Options

- **촬영 시 원본 메시·포털 절삭 유지 + 1프레임 뒤 메인 뷰 재캡처**: 촬영만으로 지형과 출구가 파손되어 Viewfinder 원작 의도 및 **절삭 대상** 정의와 충돌하고, 재캡처 1프레임 사이 카메라 시차가 발생하므로 폐기했다.
- **1차 썸네일 텍스처를 배경판으로 공용 사용**: 추가 렌더 비용은 없지만 배치 후 조각이 이동하거나 측면에서 볼 때 배경판에 원본 전경 잔상이 남으므로 기각했다.

## Consequences

- 즉석 카메라 촬영에서 `RemainingSolid` 계산, 원본 렌더 버퍼·물리 충돌 재쿠킹, `bBackdropCapturePending` 비동기 재캡처 경로가 제거된다.
- `FarDepth` 뒤쪽까지 길게 이어진 단일 대형 `APhotoPuzzlePlatform`이 촬영 대상에 포함되면, 에디터 **사진 촬영 카메라**(`FScopedHidePlatforms`)와 동일하게 배경판 패스에서 해당 액터 전체가 임시 숨김된다.
- `FSlicingStats`의 `Capture` 이벤트는 교집합 추출 비용만 기록하며 원본 절삭 관련 지표(`CellsAfter`, `Buf`, `Phys`)는 0으로 남는다.
