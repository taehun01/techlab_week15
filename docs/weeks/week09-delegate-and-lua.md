# Week 9: Make sure to delegate (Delegate, Overlap/Hit, Lua & Coroutine)

## 1. 발제 목표 요약
- 가변 인자 템플릿 기반 **`TDelegate<Args...>`** 멀티캐스트 델리게이트를 구현합니다.
- **Shape 컴포넌트**(**`UBoxComponent`, `USphereComponent`, `UCapsuleComponent`**)와 **Hit / Overlap 충돌 이벤트**를 델리게이트로 연결합니다.
- **Lua(LuaJIT/sol2)** 스크립트 엔진을 통합해 `UScriptComponent` 기반 액터 스크립팅, **핫 리로드(Hot Reload)**, **`StartCoroutine` / `wait` / `wait_until` / `move_to` 코루틴 스케줄러**를 구현하고 **3번째 게임잼**을 완수합니다.

---

## 2. 현재 Kurisu 엔진 아키텍처

```mermaid
flowchart LR
    subgraph CppEvents["C++ Delegates & Physics Events"]
        Phys["FPhysScene::DispatchSimulationEvents<br/>& UWorld::UpdatePhysicsOverlaps"]
        Prim["UPrimitiveComponent<br/>(OnComponentHit / BeginOverlap / EndOverlap)"]
        Del["TDelegate&lt;Args...&gt;<br/>(UUID Liveness + Snapshot Broadcast)"]
    end
    subgraph LuaRuntime["Lua (sol2) & Coroutines"]
        Mgr["FLuaScriptManager<br/>(Shared sol::state)"]
        Inst["FLuaScriptInstance<br/>(Per-Actor sol::environment + HotReload)"]
        Coro["FCoroutineScheduler<br/>(sol::thread + Time/Until/Move/Frame)"]
    end

    Phys --> Prim
    Prim --> Del
    Prim -->|"AActor::CallScripts(OnHit/OnOverlap)"| Inst
    Mgr --> Inst
    Inst --> Coro
```

---

## 3. 주요 구현 및 기술 상세

### 3.1 수명 안전 멀티캐스트 `TDelegate`
- **구현 ([`Delegate.h`](../../Source/Runtime/Core/Delegate/Delegate.h))**: `DECLARE_DELEGATE` 매크로가 `TDelegate<Args...>` 타입을 선언합니다.
  - `AddDynamic(UObject* Instance, MemFunc)`: 등록 시점과 호출 직전 `TryGetLiveObjectUUID`로 객체 생존 여부 및 `UUID` 일치 여부를 검사하여, 이미 파괴된 `UObject`나 주소가 재사용된 객체 호출을 원천 차단합니다.
  - `AddRaw` / `Add`: 비-`UObject` 포인터 및 람다 바인딩을 지원합니다.
  - **안전한 브로드캐스트**: `Broadcast` 호출 시 `Handlers` 벡터의 스냅샷을 복사해 순회하므로, 콜백 실행 도중 자기 자신이나 다른 핸들러를 `Remove` / `Add`해도 이터레이터가 무효화되지 않습니다.

### 3.2 Shape 컴포넌트 & Hit/Overlap 디스패치
- **Shape 계층**: [`ShapeComponent.h`](../../Source/Runtime/Components/ShapeComponent.h) 아래 [`BoxComponent.h`](../../Source/Runtime/Components/BoxComponent.h), [`SphereComponent.h`](../../Source/Runtime/Components/SphereComponent.h), [`CapsuleComponent.h`](../../Source/Runtime/Components/CapsuleComponent.h)가 위치합니다.
- **이벤트 전파 경로**:
  - **Overlap**: [`WorldCollision.cpp`](../../Source/Runtime/Engine/WorldCollision.cpp)의 `UWorld::UpdatePhysicsOverlaps`가 매 틱 `FBodyOverlapFilter`로 PhysX `overlap` 쿼리를 수행하고 이전 프레임 집합과 비교해 `BeginComponentOverlap` / `EndComponentOverlap`을 호출합니다.
  - **Hit**: [`PhysScene.cpp`](../../Source/Runtime/Physics/PhysScene.cpp)의 `DispatchSimulationEvents`가 `PendingHits`를 비우며 `OnComponentHit` 델리게이트를 브로드캐스트하고, `AActor::NotifyHit` / `NotifyActorBeginOverlap`을 통해 액터에 부착된 Lua 스크립트의 `"OnHit"`, `"OnBeginOverlap"`, `"OnEndOverlap"`을 자동 호출합니다.

### 3.3 Lua (`sol2`) 격리 환경, 핫 리로드 & 코루틴 스케줄러
- **공유 VM + 액터별 격리 환경**: [`LuaScriptManager.h`](../../Source/Runtime/Script/LuaScriptManager.h)가 단일 `sol::state`와 `FLuaBindings::Register`를 관리하고, [`LuaScriptInstance.h`](../../Source/Runtime/Script/LuaScriptInstance.h)가 각 [`UScriptComponent`](../../Source/Runtime/Components/ScriptComponent.h)마다 독립된 `sol::environment`를 생성해 `obj`(`FLuaActorRef`: `TWeakObjectPtr` + `UUID` 검증 래퍼, [`LuaActorRef.h`](../../Source/Runtime/Script/LuaActorRef.h))와 핫 리로드 간 유지되는 `script_state` 테이블을 주입합니다.
- **핫 리로드 (`ReloadIfChanged`)**: PIE 실행 중 0.5초 주기로 파일 수정 시각(`fs::last_write_time`)을 검사해 변경 시 해당 액터의 코루틴과 콜백 바인딩을 정리한 뒤 스크립트를 재로드하고 `OnReload`를 호출합니다.
- **코루틴 스케줄러 ([`CoroutineScheduler.h`](../../Source/Runtime/Script/CoroutineScheduler.h))**: `StartCoroutine(fn)`이 `sol::thread`를 생성해 GC로부터 Lua 스택을 보호한 채 첫 `yield`까지 즉시 실행합니다. `wait(sec)`, `wait_frame()`, `wait_until(cond)`, `move_to(target, speed)`, `wait_until_move_done()` 5가지 대기 모드를 `UWorld::Tick`에서 재개(`lua_resume`)하며, 액터 종료 또는 핫 리로드 시 `StopAll(Owner)`로 안전하게 정리합니다.

---

## 4. 초기 발제 대비 발전 및 변경점
- **전역 Lua 바인딩 → `sol::environment` 격리 + `FLuaActorRef` 안전 핸들**: 초기 발제의 단일 전역 `lua["obj"]` 모델은 다수 액터의 함수 충돌(`BeginPlay`, `Tick` 덮어쓰기)을 막기 위해 액터별 `sol::environment` 격리 구조와 파괴된 액터 접근 시 `sol::error`를 던지는 `FLuaActorRef` / `FLuaComponentRef`로 발전했습니다.
- **바인딩 모듈 대규모 확장**: 기본 Transform/Overlap 외에도 물리(`LuaBindingsPhysics.cpp`), 애니메이션/블루프린트(`LuaBindingsAnimation.cpp`), 내비게이션/입력/카메라(`LuaBindingsInput.cpp`), UI/사운드(`LuaBindings.cpp`), 차량(`LuaBindingsVehicle.cpp`)까지 Lua API로 노출되었습니다.

---

## 5. 관련 소스 경로
- [`Delegate.h`](../../Source/Runtime/Core/Delegate/Delegate.h) — UUID 수명 검증 및 스냅샷 브로드캐스트 `TDelegate`
- [`PrimitiveComponent.h`](../../Source/Runtime/Components/PrimitiveComponent.h), [`ShapeComponent.h`](../../Source/Runtime/Components/ShapeComponent.h) — Hit/Overlap 델리게이트 및 Shape 컴포넌트
- [`WorldCollision.cpp`](../../Source/Runtime/Engine/WorldCollision.cpp) — 프레임별 Overlap 차분 검출
- [`LuaScriptManager.h`](../../Source/Runtime/Script/LuaScriptManager.h), [`LuaScriptInstance.h`](../../Source/Runtime/Script/LuaScriptInstance.h) — `sol::state`, `sol::environment`, 핫 리로드
- [`CoroutineScheduler.h`](../../Source/Runtime/Script/CoroutineScheduler.h), [`LuaActorRef.h`](../../Source/Runtime/Script/LuaActorRef.h) — 코루틴 스케줄러 및 약참조 핸들
- [`LuaBindings.h`](../../Source/Runtime/Script/LuaBindings.h), [`ScriptComponent.h`](../../Source/Runtime/Components/ScriptComponent.h) — 엔진 API Lua 바인딩 및 스크립트 컴포넌트

---
[← 이전 주차: Week 8](./week08-shadow.md) | [아키텍처](../architecture.md) | [목차 (README)](../../README.md) | [다음 주차: Week 9+ →](./week09p-light-camera-action.md)
