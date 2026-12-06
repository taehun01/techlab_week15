#include "EnginePCH.h"
#include "LuaBindingsInternal.h"

#include "Core/EngineTimer.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "Input/InputSystem.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraShakeBase.h"
#include "GameFramework/Character.h"
#include "Components/CapsuleComponent.h"
#include "Navigation/NavigationSystem.h"
#include "Script/LuaActorRef.h"

namespace
{
	const char* NavResultName(ENavigationQueryResult Status)
	{
		switch (Status)
		{
		case ENavigationQueryResult::Success: return "Success";
		case ENavigationQueryResult::PartialPath: return "PartialPath";
		case ENavigationQueryResult::NoPath: return "NoPath";
		case ENavigationQueryResult::NoNavigationData: return "NoNavigationData";
		default: return "Error";
		}
	}

	APlayerController* GetOwnerPlayerController(sol::this_environment& Env)
	{
		AActor* Owner = LuaBindingsDetail::OwnerFromEnv(Env);
		UWorld* World = Owner ? Owner->GetWorld() : nullptr;
		APlayerController* Controller = World ? World->GetPlayerController() : nullptr;
		return Controller && Controller->GetPawn() == Owner ? Controller : nullptr;
	}

	EKeyCode ToKeyCode(const std::string& Name)
	{
		if (Name.size() == 1 && std::isalnum(static_cast<unsigned char>(Name[0])))
		{
			// 알파벳 또는 숫자 키를 EKeyCode로 변환
			return static_cast<EKeyCode>(std::toupper(static_cast<unsigned char>(Name[0])));
		}

		static const TMap<std::string, EKeyCode> KeyMap =
		    {
		        {"space", EKeyCode::Space},
		        {"enter", EKeyCode::Enter},
		        {"escape", EKeyCode::Escape},
		        {"tab", EKeyCode::Tab},
		        {"shift", EKeyCode::Shift},
		        {"backspace", EKeyCode::Backspace},
		        {"ctrl", EKeyCode::Control},
		        {"alt", EKeyCode::Alt},
		        {"left", EKeyCode::Left},
		        {"right", EKeyCode::Right},
		        {"up", EKeyCode::Up},
		        {"down", EKeyCode::Down},
		    };

		std::string Lower = Name;
		std::transform(Lower.begin(), Lower.end(), Lower.begin(), [](unsigned char c)
		               { return std::tolower(c); });
		if (const EKeyCode* Code = KeyMap.Find(Lower))
		{
			return *Code;
		}
		throw sol::error("Unknown key name: " + Name);
	}
}

namespace LuaBindingsDetail
{
	void RegisterInput(sol::state& Lua)
	{
		Lua.set_function("IsPlayerControlled", [](sol::this_environment Env)
		                 { return GetOwnerPlayerController(Env) != nullptr; });
		// 플레이어 컨트롤러가 빙의한 캐릭터를 Goal로 경로 이동시킨다. 어느 액터의 스크립트에서 불러도 된다
		// (예: 지형 액터에 붙은 LandscapeClick.lua). AcceptanceRadius를 생략하면 컨트롤러 기본값을 쓴다.
		// GoalExtentH/GoalExtentV(cm)를 주면 내비메시 밖을 찍어도 그 범위 안의 가장 가까운 지점까지 간다.
		// 둘 다 생략하면 에이전트의 기본 Query Extent를 쓰고, 하나만 주면 나머지는 기본값(수평 75, 수직 100)이다.
		// 반환값: "Success", "PartialPath", "NoPath", "NoNavigationData", "NotPlayerControlled"(컨트롤러 없음), "Error"
		Lua.set_function("MoveToLocation", [](sol::this_environment Env, const FVector& Goal, sol::optional<float> AcceptanceRadius,
		                                      sol::optional<float> GoalExtentH, sol::optional<float> GoalExtentV)
		                 {
			                 APlayerController* Controller = WorldFromEnv(Env, "MoveToLocation")->GetPlayerController();
			                 if (!Controller)
				                 return "NotPlayerControlled";

			                 FNavQueryExtent GoalExtent;
			                 if (GoalExtentH)
				                 GoalExtent.Horizontal = *GoalExtentH;
			                 if (GoalExtentV)
				                 GoalExtent.Vertical = *GoalExtentV;
			                 const bool bOverride = GoalExtentH || GoalExtentV;
			                 const auto Result = Controller->MoveToLocation(Goal, AcceptanceRadius.value_or(12.0f),
			                                                                bOverride ? &GoalExtent : nullptr);
			                 switch (Result.Status)
			                 {
			                 case ENavigationQueryResult::Success: return "Success";
			                 case ENavigationQueryResult::PartialPath: return "PartialPath";
			                 case ENavigationQueryResult::NoPath: return "NoPath";
			                 case ENavigationQueryResult::NoNavigationData: return "NoNavigationData";
			                 default: return "Error";
			                 }
		                 });

		// 이 스크립트의 캐릭터 발밑에서 Goal까지 경로를 "질의만" 한다 (이동은 하지 않는다).
		// 컨트롤러가 없는 AI 캐릭터가 경로를 받아 직접 따라갈 때 쓴다. Extent 규칙은 MoveToLocation과 같다.
		// 반환값: 상태 문자열, 경로 지점 배열(1부터, 내비메시 표면 좌표. 실패하면 nil)
		Lua.set_function("FindNavPath", [](sol::this_environment Env, sol::this_state State, const FVector& Goal,
		                                   sol::optional<float> GoalExtentH, sol::optional<float> GoalExtentV)
		                     -> std::tuple<std::string, sol::object>
		                 {
			                 AActor* Owner = OwnerFromEnv(Env);
			                 const auto* Character = Cast<ACharacter>(Owner);
			                 if (!Character || !Character->CapsuleComponent)
				                 return {"Error", sol::lua_nil};
			                 UNavigationSystemV1* Navigation = UNavigationSystemV1::GetCurrent(Owner->GetWorld());
			                 if (!Navigation)
				                 return {"NoNavigationData", sol::lua_nil};

			                 FVector Start = Character->GetActorLocation();
			                 const float HalfHeight = Character->CapsuleComponent->GetScaledCapsuleHalfHeight();
			                 Start.Z -= HalfHeight;
			                 FNavAgentProperties QueryAgent;
			                 QueryAgent.Radius = Character->CapsuleComponent->GetScaledCapsuleRadius();
			                 QueryAgent.Height = HalfHeight * 2.0f;

			                 FNavQueryExtent GoalExtent;
			                 if (GoalExtentH)
				                 GoalExtent.Horizontal = *GoalExtentH;
			                 if (GoalExtentV)
				                 GoalExtent.Vertical = *GoalExtentV;
			                 const bool bOverride = GoalExtentH || GoalExtentV;
			                 const FNavigationPathResult Result = Navigation->FindPathToLocationSynchronously(
			                     Start, Goal, QueryAgent, bOverride ? &GoalExtent : nullptr);

			                 if (Result.Status != ENavigationQueryResult::Success && Result.Status != ENavigationQueryResult::PartialPath)
				                 return {NavResultName(Result.Status), sol::lua_nil};
			                 sol::state_view Lua(State);
			                 sol::table Points = Lua.create_table(static_cast<int>(Result.PathPoints.Num()), 0);
			                 for (int32 Index = 0; Index < Result.PathPoints.Num(); ++Index)
				                 Points[Index + 1] = Result.PathPoints[Index];
			                 return {NavResultName(Result.Status), Points};
		                 });

		// 지정 좌표를 내비메시 표면에 투영한다. 실패하거나 내비 데이터가 없으면 nil을 반환한다.
		// AgentRadius/AgentHeight를 하나라도 주면 해당 에이전트 규격에 맞는 내비메시를 사용하고,
		// ExtentH/ExtentV를 하나라도 주면 탐색 반경(생략 축은 기본값 75 / 100)을 덮어쓴다.
		Lua.set_function("ProjectPointToNavigation",
		                 [](sol::this_environment Env, const FVector& Point,
		                    sol::optional<float> AgentRadius, sol::optional<float> AgentHeight,
		                    sol::optional<float> ExtentH, sol::optional<float> ExtentV)
		                     -> sol::optional<FVector>
		                 {
			                 AActor* Owner = OwnerFromEnv(Env);
			                 UWorld* World = Owner ? Owner->GetWorld() : nullptr;
			                 UNavigationSystemV1* Navigation = UNavigationSystemV1::GetCurrent(World);
			                 if (!Navigation)
				                 return sol::nullopt;

			                 FNavQueryExtent Extent;
			                 if (ExtentH)
				                 Extent.Horizontal = *ExtentH;
			                 if (ExtentV)
				                 Extent.Vertical = *ExtentV;
			                 const bool bOverrideExtent = ExtentH.has_value() || ExtentV.has_value();
			                 const FNavQueryExtent* ExtentPtr = bOverrideExtent ? &Extent : nullptr;

			                 FVector Projected = FVector::ZeroVector;
			                 bool bProjected = false;
			                 if (AgentRadius || AgentHeight)
			                 {
				                 FNavAgentProperties QueryAgent;
				                 if (AgentRadius)
					                 QueryAgent.Radius = *AgentRadius;
				                 if (AgentHeight)
					                 QueryAgent.Height = *AgentHeight;
				                 bProjected = Navigation->ProjectPointToNavigation(Point, QueryAgent, Projected, ExtentPtr);
			                 }
			                 else
			                 {
				                 bProjected = Navigation->ProjectPointToNavigation(Point, Projected, ExtentPtr);
			                 }

			                 if (!bProjected)
				                 return sol::nullopt;
			                 return Projected;
		                 });

		Lua.set_function("IsKeyDown", [](const std::string& K)
		                 { return FInputSystem::IsKeyDown(ToKeyCode(K)); });
		Lua.set_function("IsKeyPressed", [](const std::string& K)
		                 { return FInputSystem::IsKeyPressed(ToKeyCode(K)); });
		Lua.set_function("IsKeyReleased", [](const std::string& K)
		                 { return FInputSystem::IsKeyReleased(ToKeyCode(K)); });

		Lua.set_function("IsLeftMouseButtonPressed", []()
		                 { return FInputSystem::IsMousePressed(EMouseButton::Left); });

		Lua.set_function("IsRightMouseButtonPressed", []()
		                 { return FInputSystem::IsMousePressed(EMouseButton::Right); });

		// Viewport 포지션을 반환한다.
		Lua.set_function("GetMousePosition", [](sol::this_environment ThisEnv)
		                 {
			AActor* Owner = OwnerFromEnv(ThisEnv);
			if (!Owner)
			{
				throw sol::error("GetMousePosition must be called from a coroutine with an Actor context.");
			}

			UWorld* World = Owner->GetWorld();
			if (!World)
			{
				throw sol::error("GetMousePosition must be called from a coroutine with an Actor context.");
			}

			FWorldContext* Context =
				GEngine ? GEngine->GetWorldContextFromWorld(World) : nullptr;

			if (!Context || !Context->GameViewport)
			{
				throw sol::error("GetMousePosition must be called from a coroutine with an Actor context.");
			}

			FGameViewportClient* Viewport = Context->GameViewport.get();

			const FRect& ViewportRect = Viewport->GetRect();

			POINT Mouse{};
			if (!::GetCursorPos(&Mouse))
			{
				throw sol::error("Failed to get mouse cursor position.");
			}

			const float LocalX = static_cast<float>(Mouse.x) - ViewportRect.X;
			const float LocalY = static_cast<float>(Mouse.y) - ViewportRect.Y;

			return std::make_tuple(
				LocalX,
				LocalY); });
		Lua.set_function("GetViewportSize",
		                 [](sol::this_environment ThisEnv) -> std::tuple<float, float>
		                 {
			                 AActor* Owner = OwnerFromEnv(ThisEnv);
			                 if (!Owner)
			                 {
				                 throw sol::error("GetMousePosition must be called from a coroutine with an Actor context.");
			                 }

			                 UWorld* World = Owner->GetWorld();
			                 if (!World)
			                 {
				                 throw sol::error("GetMousePosition must be called from a coroutine with an Actor context.");
			                 }

			                 FWorldContext* Context =
			                     GEngine ? GEngine->GetWorldContextFromWorld(World) : nullptr;

			                 if (!Context || !Context->GameViewport)
			                 {
				                 throw sol::error("GetMousePosition must be called from a coroutine with an Actor context.");
			                 }

			                 FGameViewportClient* Viewport = Context->GameViewport.get();

			                 const FRect& ViewportRect = Viewport->GetRect();

			                 return std::make_tuple(
			                     static_cast<float>(ViewportRect.Width),
			                     static_cast<float>(ViewportRect.Height));
		                 });
		Lua.set_function("SetShowMouseCursor",
						[](sol::this_environment Env, bool bShow)
		                {
							// 스크립트가 실행 중인 월드의 커서 표시 설정
							if (APlayerController* PC = WorldFromEnv(Env, "SetShowMouseCursor")->GetPlayerController())
							{
								PC->SetShowMouseCursor(bShow);
							}
						});

		Lua.set_function("SetIgnoreLookInput",
						[](sol::this_environment Env, bool bIgnore)
		                {
							// 커서 이동과 카메라 회전을 분리하는 보기 입력 설정
							if (APlayerController* PC = WorldFromEnv(Env, "SetIgnoreLookInput")->GetPlayerController())
							{
								PC->SetIgnoreLookInput(bIgnore);
							}
						});

		Lua.set_function("GetMouseCaptureMode", [](sol::this_environment Env) -> sol::optional<std::string>
		                 {
			                 UWorld* World = WorldFromEnv(Env, "GetMouseCaptureMode");
			                 const FWorldContext* Context = GEngine ? GEngine->GetWorldContextFromWorld(World) : nullptr;
			                 if (!Context || !Context->GameViewport)
				                 return sol::nullopt;
			                 switch (Context->GameViewport->GetMouseCaptureMode())
			                 {
			                 case EMouseCaptureMode::NoCapture: return std::string("NoCapture");
			                 case EMouseCaptureMode::CapturePermanently: return std::string("CapturePermanently");
			                 default: return sol::nullopt;
			                 }
		                 });
		Lua.set_function("SetMouseCaptureMode",
						[](sol::this_environment Env, const std::string& Mode)
		                {
							// 현재 월드에 연결된 뷰포트의 캡처 방식 선택
							UWorld* World = WorldFromEnv(Env, "SetMouseCaptureMode");
							FWorldContext* Context = GEngine ? GEngine->GetWorldContextFromWorld(World) : nullptr;
							if (!Context || !Context->GameViewport)
							{
								return false;
							}

							if (Mode == "NoCapture")
							{
								return Context->GameViewport->SetMouseCaptureMode(EMouseCaptureMode::NoCapture);
							}
							if (Mode == "CapturePermanently")
							{
								return Context->GameViewport->SetMouseCaptureMode(EMouseCaptureMode::CapturePermanently);
							}
							return false;
						});

		Lua.set_function("IsWorldClickEnabled", [](sol::this_environment Env)
		                 {
			                 UWorld* World = WorldFromEnv(Env, "IsWorldClickEnabled");
			                 const APlayerController* PC = World->GetPlayerController();
			                 return PC && PC->IsWorldClickEnabled();
		                 });
		Lua.set_function("SetWorldClickEnabled",
						[](sol::this_environment Env, bool bEnabled)
		                {
							// 이 월드의 게임 컨트롤러에서 우클릭의 목적지 선택 여부 설정
							UWorld* World = WorldFromEnv(Env, "SetWorldClickEnabled");
							if (APlayerController* PC = World->GetPlayerController())
							{
								PC->SetWorldClickEnabled(bEnabled);
								return true;
							}
							return false;
						});

		Lua.set_function("ConsumeCursorClick",
						[](sol::this_environment Env) -> std::tuple<sol::optional<float>, sol::optional<float>>
		                {
							// 이번 프레임의 선택 좌표를 한 번만 꺼내서 Lua에 전달
							UWorld* World = WorldFromEnv(Env, "ConsumeCursorClick");
							APlayerController* PC = World->GetPlayerController();
							if (!PC)
							{
								return {};
							}

							const TOptional<FVector2> Click = PC->ConsumeCursorClick();
							if (!Click)
							{
								return {};
							}
							return {sol::optional<float>(Click->X), sol::optional<float>(Click->Y)};
						});

		// 이번 프레임에 굴린 휠 칸 수를 꺼낸다 (위로 +, 아래로 -, 없으면 0). 한 프레임에 한 번만 읽힌다.
		Lua.set_function("ConsumeMouseWheel", [](sol::this_environment Env)
		                 {
			                 APlayerController* PC = WorldFromEnv(Env, "ConsumeMouseWheel")->GetPlayerController();
			                 return PC ? PC->ConsumeMouseWheel() : 0.0f;
		                 });

		// 플레이어 컨트롤러가 빙의한 Pawn. 지형처럼 다른 액터의 스크립트에서 플레이어 카메라를 다룰 때 쓴다.
		Lua.set_function("GetPlayerPawn", [](sol::this_environment Env) -> sol::optional<FLuaActorRef>
		                 {
			                 APlayerController* PC = WorldFromEnv(Env, "GetPlayerPawn")->GetPlayerController();
			                 APawn* Pawn = PC ? PC->GetPawn() : nullptr;
			                 if (!Pawn)
				                 return sol::nullopt;
			                 return FLuaActorRef::Make(Pawn);
		                 });

		Lua.set_function("ScreenToWorldRay",
		                 [](sol::this_environment Env, float X, float Y)
		                     -> std::tuple<sol::optional<FVector>, sol::optional<FVector>>
		                 {
			                 AActor* Owner = OwnerFromEnv(Env);
			                 UWorld* World = Owner ? Owner->GetWorld() : nullptr;

			                 if (!GEngine || !World)
			                 {
				                 return {};
			                 }

			                 FWorldContext* Context =
			                     GEngine->GetWorldContextFromWorld(World);

			                 if (!Context || !Context->GameViewport)
			                 {
				                 return {};
			                 }

			                 FRay Ray;
			                 if (!Context->GameViewport->ScreenToWorldRay(X, Y, &Ray))
			                 {
				                 return {};
			                 }

			                 return {
			                     sol::optional<FVector>(Ray.Origin),
			                     sol::optional<FVector>(Ray.Direction)};
		                 });

		// 월드 위치를 HUD 위젯 좌표(왼쪽 위 원점, 화면 높이 1080 기준)로 바꾼다. 카메라 뒤거나 뷰가 없으면 nil.
		// 위젯:SetPosition과 같은 단위이므로 머리 위 체력바 같은 위젯을 캐릭터에 붙일 때 쓴다.
		Lua.set_function("WorldToHUD", [](sol::this_environment Env, const FVector& Location)
		                     -> std::tuple<sol::optional<float>, sol::optional<float>>
		                 {
			                 AActor* Owner = OwnerFromEnv(Env);
			                 UWorld* World = Owner ? Owner->GetWorld() : nullptr;
			                 FWorldContext* Context = (GEngine && World) ? GEngine->GetWorldContextFromWorld(World) : nullptr;
			                 if (!Context || !Context->GameViewport)
				                 return {};
			                 FVector2 Position;
			                 if (!Context->GameViewport->WorldToHUD(Location, &Position))
				                 return {};
			                 return {sol::optional<float>(Position.X), sol::optional<float>(Position.Y)};
		                 });

		Lua.set_function("Raycast",
		                 [](sol::this_environment Env,
		                    const FVector& Origin,
		                    const FVector& Direction) -> sol::optional<FVector>
		                 {
			                 AActor* Owner = OwnerFromEnv(Env);
			                 UWorld* World = Owner ? Owner->GetWorld() : nullptr;

			                 if (!World || Direction.Dot(Direction) <= 0.0000001f)
			                 {
				                 return sol::nullopt;
			                 }

			                 FRay Ray{
			                     Origin,
			                     Direction.Normalized()};

			                 FHitResult Hit;
			                 if (!World->LineTraceSingle(Ray, Hit))
			                 {
				                 return sol::nullopt;
			                 }

			                 return Hit.ImpactPoint;
		                 });

		// Tick(dt)의 dt를 쓰는 게 원칙. 코루틴처럼 dt를 못 받는 곳에서만 쓴다
		Lua.set_function("GetDeltaTime", []()
		                 { return EngineTimer::GetDeltaTime(); });
		Lua.set_function("GetTime", []()
		                 { return EngineTimer::GetTotalTime(); });

		// 플레이어 컨트롤러의 WASD 이동 입력을 막거나 푼다 (UE SetIgnoreMoveInput). true/false를 짝지어 부른다.
		Lua.set_function("SetIgnoreMoveInput", [](sol::this_environment Env, bool bIgnore)
		                 {
			                 if (APlayerController* Controller = WorldFromEnv(Env, "SetIgnoreMoveInput")->GetPlayerController())
				                 Controller->SetIgnoreMoveInput(bIgnore);
		                 });

		Lua.set_function("SetControlRotation", [](sol::this_environment Env, const FRotator& Rotation)
		                 {
			                 if (APlayerController* PC = WorldFromEnv(Env, "SetControlRotation")->GetPlayerController())
				                 PC->SetControlRotation(Rotation);
		                 });

		Lua.set_function("SetCinematicMode", [](sol::this_environment Env, bool bEnable)
		                 {
			                 if (APlayerController* PC = WorldFromEnv(Env, "SetCinematicMode")->GetPlayerController())
				                 PC->SetCinematicMode(bEnable);
		                 });
	}

	void RegisterCameraAction(sol::state& Lua)
	{
		Lua.set_function("StartHitStop",
		                 [](sol::this_environment Env, float Duration, float Dilation)
		                 {
			                 WorldFromEnv(Env, "StartHitStop")->StartHitStop(Duration, Dilation);
		                 });

		Lua.set_function("StartCameraShake",
		                 [](sol::this_environment Env, float Scale) -> bool
		                 {
			                 UWorld* World = WorldFromEnv(Env, "StartCameraShake");
			                 APlayerController* PC = World->GetPlayerController();
			                 APlayerCameraManager* PCM = PC ? PC->GetCameraManager() : nullptr;

			                 if (!PCM)
				                 return false;

			                 UClass* ShakeClass = UCameraShakeBase::StaticClass();
			                 auto* Settings = static_cast<UCameraShakeBase*>(
			                     ShakeClass->GetDefaultObject());

			                 if (!Settings)
				                 return false;

			                 // Lua에서는 Scale로 세기를 조절한다.
			                 Settings->Duration = 1.0f;
			                 Settings->BlendInTime = 0.05f;
			                 Settings->BlendOutTime = 0.3f;
			                 Settings->RotationPitch.Amplitude = 2.0f;
			                 Settings->RotationPitch.Frequency = 10.0f;
			                 Settings->RotationYaw.Amplitude = 1.0f;
			                 Settings->RotationYaw.Frequency = 13.0f;

			                 return PCM->StartCameraShake(ShakeClass, Scale) != nullptr;
		                 });

		Lua.set_function("StopAllCameraShakes",
		                 [](sol::this_environment Env, bool bImmediately)
		                 {
			                 UWorld* World = WorldFromEnv(Env, "StopAllCameraShakes");
			                 APlayerController* PC = World->GetPlayerController();
			                 APlayerCameraManager* PCM = PC ? PC->GetCameraManager() : nullptr;

			                 if (PCM)
			                 {
				                 PCM->StopAllCameraShakes(bImmediately);
			                 }
		                 });
	}
}
