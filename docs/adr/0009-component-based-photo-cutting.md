# 절삭·조각 촬영 로직과 대상 정책을 `UPhotoCuttableComponent`로 분리한다

기존에는 **절삭 대상**과 조각 **사진 촬영** 로직이 `APhotoPuzzlePlatform` 액터에 종속되어 일반 씬의 스태틱 메시를 절삭할 수 없었고, **촬영 대상**·**절삭 대상** 정책이 `PhotoPuzzlePolicy.lua`(구 ADR 0002)와 액터 프로퍼티에 이원화되어 있었다. 이를 Gameplay 모듈의 `UPhotoCuttableComponent`로 분리해 임의의 `AStaticMeshActor`에 부착할 수 있게 하고, `UStaticMeshComponent`가 볼록 헐 충돌(`PrepareConvexCollision`)까지 직접 지원하도록 확장해 `APhotoPuzzlePlatform`과 `PhotoPuzzlePolicy.lua`를 제거한다.

## Considered Options

- **Lua 정책 유지(구 ADR 0002 `PhotoPuzzlePolicy.lua`)**: 기존에 사용하던 방식이나, 실제로는 이름 기반 예외(`PhotoSourcePlatform`) 외에 동적 스크립트 정책이 거의 쓰이지 않았고 에디터에서 씬 오브젝트별 절삭·촬영 가능 여부를 직관적으로 확인·수정하기 어려워 폐기했다. 대신 `UPhotoCuttableComponent`의 에디터 노출 프로퍼티(`bCanBeCut`, `bCanBeCaptured`, `CutMode`)와 `UPhotoProtectionComponent`로 정책을 일원화한다.
- **`APhotoPuzzlePlatform`을 얇은 래퍼로 유지**: 기존 씬 파일 호환은 쉽지만, 씬에 `APhotoPuzzlePlatform`과 `AStaticMeshActor` 두 종류의 정적 메시 액터가 영구히 공존해 레벨 작업과 유지보수가 복잡해지므로 기각했다. 기존 18개 씬을 `AStaticMeshActor` + `UPhotoCuttableComponent`로 1:1 마이그레이션하고 `APhotoPuzzlePlatform`을 제거한다.
- **절삭 컴포넌트를 Runtime 모듈에 두고 `AStaticMeshActor`에 기본 부착**: 엔진 Runtime 모듈이 게임플레이 사진 퍼즐 규칙에 오염되고, 절삭되면 안 되는 일반 장식·기믹 메시까지 일괄 대상이 되므로 기각했다. Gameplay 모듈의 명시적 부착(Opt-in) 컴포넌트로 두고 씬 마이그레이션으로 기존 대상을 전환한다.
- **솔리드 절삭 전용(열린 메시 거부)**: TetGen 3D CDT + `.kcutsolid` 베이크로 닫힌 고폴리 메시는 솔리드 절삭이 가능하지만, 일반 스태틱 메시 중 단면 평면·식생 등 열린/비다양체(`OpenOrNonManifold`) 메시 때문에 **사진 배치** 전체가 실패하는 문제를 피하기 위해 `CutMode(Auto / SolidOnly / SurfaceOnly)`를 두고 `Auto`에서 `OpenOrNonManifold`일 때만 표면 절삭으로 폴백한다.

## Consequences

- 기존 18개 `.scene` 파일의 모든 `APhotoPuzzlePlatform`은 `AStaticMeshActor` + `UPhotoCuttableComponent`로 무손실 마이그레이션해야 하며, `PhotoSourcePlatform` 이름 예외는 `bCanBeCaptured = true`로 이관한다.
- `UStaticMeshComponent`에 `PrepareConvexCollision`이 추가되어 `UBoxComponent` 없이 단일 `AStaticMeshActor`로 정적(트라이앵글 메시)과 동적(볼록 헐 물리) 절삭·배치 조각을 모두 처리한다.
- `APortalActor`(**순간이동기**)는 1차 범위에서 기존 표면 절삭 경로를 유지하며, 추후 `CutMode::SurfaceOnly`와 절삭 콜백으로 통합할 수 있다.
- 구 `docs/adr/0002-lua-photo-target-policy.md`는 이 ADR로 대체되어 삭제한다.
