# 시네마틱 연출은 별도 C++ 시퀀서 대신 Lua 코루틴과 카메라 바인딩으로 정의한다

엔진에는 별도의 Sequencer/Timeline 에셋 시스템이 없지만 `UScriptComponent`·`FCoroutineScheduler`(코루틴, PIE 핫 리로드)와 `APlayerCameraManager`(`SetViewTarget` 블렌딩, 페이드, 레터박스)가 이미 구현되어 있다. 따라서 **인트로 시네마틱**을 포함한 시네마틱 연출은 씬 액터에 부착한 Lua 코루틴 스크립트로 흐름을 정의하고, 저수준 카메라·액터 제어 바인딩과 원자적 **시네마틱 모드** 토글(`SetCinematicMode`)만 C++로 제공한다.

## Considered Options

- **범용 C++ 시퀀서/타임라인 시스템 신규 구축**: 에디터 트랙 UI, 키프레임 직렬화, 런타임 평가기까지 새로 설계해야 해 도입부 연출 1건을 구현하는 목표 대비 범위와 유지비용이 과도하므로 기각했다.
- **C++ 전용 하드코딩 상태 머신**: 바인딩 작업 없이 빠르게 만들 수 있지만, 보행 경로·카메라 오프셋·블렌딩 시간·페이싱을 수정할 때마다 C++ 재컴파일이 필요하고 다른 스테이지 연출로 재사용하기 어려워 기각했다.
- **Lua에서 입력·HUD·트리거 잠금을 개별 호출로 조합**: 잠금 항목(커스텀 게임플레이 입력, 일시정지 메뉴, HUD, 자막/키힌트 트리거, 되감기 샘플 기록, 상호작용 포커스) 중 하나라도 누락하거나 예외/스킵 시 복원을 빠뜨리면 상태 오염이 발생한다. 연출 흐름은 Lua에 맡기되 상태 격리와 복원은 C++의 단일 `SetCinematicMode(bool)` 호출로 원자적으로 보장한다.

## Consequences

- `StartCameraFade`, `StopCameraFade`, `SetLetterbox`, `SpawnCameraActor`, `SetControlRotation`, `Actor:SetHiddenInGame`, `SetCinematicMode`를 Lua 바인딩에 추가한다.
- 시네마틱 연출의 경로·속도·카메라 오프셋·타이밍은 Lua 스크립트 상단 설정 테이블로 분리되어 PIE 핫 리로드로 즉시 튜닝할 수 있다.
- 스크립트 중단(`EndPlay`)·스킵·맵 언로드 시에도 **시네마틱 모드** 해제, 레터박스/페이드 정리, 임시 스폰 액터 정리가 반드시 보장되어야 한다.
- 씬 진입 조건(메인 메뉴 게임 시작 vs **순간이동기** 복귀/에디터 직접 실행)은 `UGameInstance` 키-값 저장소(`SetGameValue`/`GetGameValue`)를 통해 맵 전환 간에 전달한다.
