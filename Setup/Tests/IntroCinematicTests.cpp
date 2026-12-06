#include "EnginePCH.h"
#include "Asset/AssetManager.h"
#include "Audio/AudioDevice.h"
#include "Audio/SoundWave.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Components/ScriptComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Core/Misc/Paths.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/Engine.h"
#include "Engine/GameEngine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Actor/SkeletalMeshActor.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/WorldSettings.h"
#include "Gameplay/MainMenu/MainMenu.h"
#include "Gameplay/PhotoPuzzle/PhotoGimmicks.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Input/InputSystem.h"
#include "Input/KeyCode.h"
#include "Physics/PhysicsSystem.h"
#include "Render/RenderCommand.h"
#include "Render/RenderDevice.h"
#include "Render/RenderResourceManager.h"
#include "Script/LuaBindings.h"
#include "Script/LuaScriptManager.h"
#include "UI/PanelWidget.h"

#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	constexpr uint32 BlockFrames = 128;
	constexpr uint32 OutputSampleRate = 24000;
	constexpr float FixedDt = 1.0f / 60.0f;

	// 실제 오디오 장치 없이 믹서 출력을 메모리에서 검증하기 위한 플랫폼 구현체
	class FBufferAudioPlatform final : public IAudioPlatformInterface
	{
	public:
		bool OpenAudioStream(const FAudioStreamParams& InParams, FAudioRenderCallback InCallback) override
		{
			Params = InParams;
			Params.SampleRate = OutputSampleRate;
			Params.NumChannels = 1;
			RenderCallback = std::move(InCallback);
			return true;
		}

		bool StartAudioStream() override { return true; }
		void StopAudioStream() override {}
		void CloseAudioStream() override { RenderCallback = {}; }
		const FAudioStreamParams& GetStreamParams() const override { return Params; }

		std::vector<float> Render(uint32 Frames = BlockFrames)
		{
			std::vector<float> Output(Frames, 0.0f);
			if (RenderCallback)
				RenderCallback(Output.data(), Frames, Params.NumChannels);
			return Output;
		}

	private:
		FAudioStreamParams Params;
		FAudioRenderCallback RenderCallback;
	};

	bool Check(bool bPassed, std::string_view Message)
	{
		if (!bPassed)
			std::cerr << "[FAIL] " << Message << '\n';
		return bPassed;
	}

	bool IsSilent(const std::vector<float>& Output)
	{
		return std::all_of(Output.begin(), Output.end(), [](float Sample) { return std::abs(Sample) < 1.0e-6f; });
	}

	bool VecNearEqual(const FVector& A, const FVector& B, float Eps = 1.0f)
	{
		return std::abs(A.X - B.X) <= Eps && std::abs(A.Y - B.Y) <= Eps && std::abs(A.Z - B.Z) <= Eps;
	}

	template <typename TActor>
	int32 CountActorsOfClass(UWorld* World)
	{
		if (!World)
			return 0;
		int32 Count = 0;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level)
				continue;
			for (AActor* Actor : Level->GetActors())
				if (Actor && !World->IsPendingDestroy(Actor) && Cast<TActor>(Actor))
					++Count;
		}
		return Count;
	}

	template <typename TActor>
	TActor* FindFirstActorOfClass(UWorld* World)
	{
		if (!World)
			return nullptr;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level)
				continue;
			for (AActor* Actor : Level->GetActors())
				if (Actor && !World->IsPendingDestroy(Actor))
					if (TActor* Typed = Cast<TActor>(Actor))
						return Typed;
		}
		return nullptr;
	}

	void UpdateAudioListener(UGameEngine& Engine, UWorld* World)
	{
		FAudioDevice* Device = Engine.GetMainAudioDevice();
		if (!Device || !World)
			return;
		if (APlayerController* PC = World->GetPlayerController())
		{
			FVector Location, Front, Right;
			PC->GetAudioListenerPosition(Location, Front, Right);
			Device->SetListener(World, Location, Front, Right);
		}
		Device->Update(true);
	}

	void StepWorld(UGameEngine& Engine, UWorld* World, float Dt = FixedDt)
	{
		if (!World)
			return;
		World->Tick(Dt);
		UpdateAudioListener(Engine, World);
	}

	void ClearInputState()
	{
		FInputSystem::ClearAllStates();
		FInputSystem::UpdateInputStates();
	}

	struct FIntroTestWorld
	{
		FWorldContext* Context = nullptr;
		UGameInstance* GameInstance = nullptr;
		UWorld* World = nullptr;
		APhotoPuzzlePlayerController* PC = nullptr;
		APlayerCameraManager* PCM = nullptr;
		APhotoPuzzleCharacter* Pawn = nullptr;
		ASubtitleTriggerActor* SubIntro = nullptr;
		AActor* IntroActor = nullptr;
		UScriptComponent* ScriptComp = nullptr;
	};

	bool CreateIntroTestWorld(UGameEngine& Engine, FPhysicsSystem& Physics, double PlayIntroFlag, FIntroTestWorld& Out)
	{
		ClearInputState();

		FWorldContext& Context = Engine.CreateNewWorldContext(EWorldType::Game);
		UGameInstance* GI = NewObject<UGameInstance>();
		if (!GI)
			return false;
		GI->SetWorldContext(&Context);
		GI->SetValue("PlayIntroCinematic", PlayIntroFlag);

		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, FName("IntroCinematicTestWorld"), &Physics);
		if (!World)
			return false;
		Context.SetCurrentWorld(World);
		Context.GameViewport = MakeShared<FGameViewportClient>();
		Context.GameViewport->Init(Context, &Engine);

		AWorldSettings* WorldSettings = World->EnsureWorldSettings();
		if (!WorldSettings)
			return false;
		WorldSettings->DefaultGameMode = APhotoPuzzleGameMode::StaticClass();

		const FTransform StartTransform(FRotator(0.0f, 40.0f, 0.0f), FVector(-1415.0f, -200.0f, 420.0f));
		World->SpawnActor<APlayerStart>(FName("PlayerStart"), &StartTransform);

		// 캐릭터가 낙하하지 않도록 도착 지점 아래에 바닥을 둔다.
		const FTransform FloorTransform(FRotator(0.0f, 0.0f, 0.0f), FVector(-1415.0f, -200.0f, 270.0f), FVector(10.0f, 10.0f, 1.0f));
		if (AStaticMeshActor* Floor = World->SpawnActor<AStaticMeshActor>(FName("TestFloor"), &FloorTransform))
		{
			if (UStaticMeshComponent* Mesh = Floor->GetStaticMeshComponent())
			{
				Mesh->SetMobility(EComponentMobility::Static);
				Mesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
				Mesh->SetCollisionProfileName(FName("BlockAll"));
			}
		}

		const FTransform SubTransform(FRotator(0.0f, 0.0f, 0.0f), FVector(-1560.0f, 0.0f, 420.0f), FVector(3.2f, 3.2f, 2.0f));
		ASubtitleTriggerActor* SubIntro = World->SpawnActor<ASubtitleTriggerActor>(FName("Sub_Intro"), &SubTransform);
		if (!SubIntro)
			return false;
		SubIntro->SpeakerName = "제시";
		SubIntro->DialogueLines.Add("정말... 정말로 아름다워. 예전엔 이렇게 생겼다는 거지? 세계가?");

		// World->BeginPlay() 시 IntroCinematicActor가 PlayerController보다 먼저 BeginPlay 되도록 먼저 스폰한다.
		AActor* IntroActor = World->SpawnActor<AActor>(FName("IntroCinematicActor"));
		if (!IntroActor)
			return false;
		UScriptComponent* ScriptComp = Cast<UScriptComponent>(IntroActor->AddComponent(UScriptComponent::StaticClass(), FName("ScriptComponent")));
		if (!ScriptComp)
			return false;
		ScriptComp->SetScriptPath("Content/Scripts/IntroCinematic.lua");

		World->BeginPlay();
		UpdateAudioListener(Engine, World);

		Out.Context = &Context;
		Out.GameInstance = GI;
		Out.World = World;
		Out.PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController());
		Out.PCM = Out.PC ? Out.PC->GetCameraManager() : nullptr;
		Out.Pawn = Cast<APhotoPuzzleCharacter>(World->GetPlayerPawn());
		Out.SubIntro = SubIntro;
		Out.IntroActor = IntroActor;
		Out.ScriptComp = ScriptComp;
		return Out.PC && Out.PCM && Out.Pawn;
	}

	void DestroyIntroTestWorld(UGameEngine& Engine, FIntroTestWorld& Test)
	{
		ClearInputState();
		if (Test.World)
			Engine.DestroyWorldContext(Test.World);
		Test = {};
	}

	bool VerifyCompletedCinematicState(const FIntroTestWorld& Test, std::string_view ContextLabel)
	{
		const FString Prefix = FString(ContextLabel) + ": ";
		bool bPassed = true;
		bPassed &= Check(!Test.PC->IsPauseMenuOpen(), Prefix + "PauseMenu must remain closed");
		bPassed &= Check(!Test.PC->IsCinematicMode(), Prefix + "CinematicMode must be disabled");
		bPassed &= Check(Test.PC->IsPhotoHUDVisible(), Prefix + "PhotoHUD must be visible");
		bPassed &= Check(VecNearEqual(Test.Pawn->GetActorLocation(), FVector(-1415.0f, -200.0f, 420.0f), 1.0f),
			Prefix + "PlayerPawn must arrive at (-1415, -200, 420)");
		bPassed &= Check(Test.PC->ControlRotation.Yaw >= 35.0f && Test.PC->ControlRotation.Yaw <= 44.0f,
			Prefix + "ControlRotation.Yaw must be in [35, 44]");
		bPassed &= Check(Test.PCM->GetViewTarget().Target.Get() == Test.Pawn,
			Prefix + "Camera view target must return to PlayerPawn");
		bPassed &= Check(!Test.PCM->bEnableFading, Prefix + "Camera fade must be disabled");
		bPassed &= Check(Test.PCM->LetterboxAmount <= 0.01f, Prefix + "LetterboxAmount must return to 0");
		bPassed &= Check(CountActorsOfClass<ASkeletalMeshActor>(Test.World) == 0,
			Prefix + "No temporary Kurisu ASkeletalMeshActor may remain");
		bPassed &= Check(CountActorsOfClass<ACameraActor>(Test.World) == 0,
			Prefix + "No temporary ACameraActor may remain");
		return bPassed;
	}

	// Suite 1: PlayIntroCinematic 플래그 1회 소비 및 비활성 시 분기 검증
	bool TestTriggerOneShotAndBranching(UGameEngine& Engine, FPhysicsSystem& Physics)
	{
		bool bPassed = true;
		{
			FIntroTestWorld Test;
			if (!Check(CreateIntroTestWorld(Engine, Physics, 1.0, Test), "Suite 1A: CreateIntroTestWorld failed"))
				return false;
			bPassed &= Check(Test.PC->IsCinematicMode(), "Suite 1A: PlayIntroCinematic=1.0 must start cinematic");
			bPassed &= Check(Test.GameInstance->GetValue("PlayIntroCinematic", -1.0) == 0.0,
				"Suite 1A: PlayIntroCinematic flag must be consumed to 0.0");
			DestroyIntroTestWorld(Engine, Test);
		}
		{
			FIntroTestWorld Test;
			if (!Check(CreateIntroTestWorld(Engine, Physics, 0.0, Test), "Suite 1B: CreateIntroTestWorld failed"))
				return false;
			bPassed &= Check(!Test.PC->IsCinematicMode(), "Suite 1B: PlayIntroCinematic=0.0 must skip cinematic");
			bPassed &= Check(Test.PC->IsPhotoHUDVisible(), "Suite 1B: PhotoHUD must be visible when cinematic skipped");
			bPassed &= Check(CountActorsOfClass<ACameraActor>(Test.World) == 0,
				"Suite 1B: No ACameraActor may spawn when flag is 0.0");
			bPassed &= Check(CountActorsOfClass<ASkeletalMeshActor>(Test.World) == 0,
				"Suite 1B: No ASkeletalMeshActor may spawn when flag is 0.0");
			DestroyIntroTestWorld(Engine, Test);
		}
		return bPassed;
	}

	// Suite 2: 프레임 0 상태 및 시네마틱 중 입력/타이머/트리거 격리 검증
	bool TestFrameZeroAndCinematicIsolation(UGameEngine& Engine, FPhysicsSystem& Physics)
	{
		FIntroTestWorld Test;
		if (!Check(CreateIntroTestWorld(Engine, Physics, 1.0, Test), "Suite 2: CreateIntroTestWorld failed"))
			return false;

		bool bPassed = true;
		// 프레임 0 (첫 Tick 이전) 상태 검증
		bPassed &= Check(Test.PC->IsCinematicMode(), "Suite 2: Frame-0 IsCinematicMode must be true");
		bPassed &= Check(!Test.PC->IsPhotoHUDVisible(), "Suite 2: Frame-0 PhotoHUD must be hidden");
		bPassed &= Check(Test.PCM->bEnableFading && Test.PCM->FadeAmount >= 0.99f,
			"Suite 2: Frame-0 camera fade must start fully opaque (>= 0.99)");
		bPassed &= Check(Test.PCM->LetterboxTarget == 1.0f && Test.PCM->LetterboxAmount >= 0.99f,
			"Suite 2: Frame-0 letterbox must be active (target 1.0, amount >= 0.99)");
		bPassed &= Check(Cast<ACameraActor>(Test.PCM->GetViewTarget().Target.Get()) != nullptr,
			"Suite 2: Frame-0 ViewTarget must be the cinematic ACameraActor");

		// FInputSystem 키 상태는 비운 채로 PlayerController::InputKey만 전달해 게임플레이 차단을 확인한다.
		const int32 BlockedKeys[] = {
			static_cast<int32>(EKeyCode::Escape),
			static_cast<int32>(EKeyCode::Space),
			static_cast<int32>(EKeyCode::R),
			static_cast<int32>(EKeyCode::F),
			static_cast<int32>(EKeyCode::Q),
			static_cast<int32>(EKeyCode::E),
		};
		for (int32 Frame = 0; Frame < 10; ++Frame)
		{
			for (int32 Key : BlockedKeys)
				Test.PC->InputKey(Key, true, nullptr);
			StepWorld(Engine, Test.World);
			for (int32 Key : BlockedKeys)
				Test.PC->InputKey(Key, false, nullptr);
		}

		bPassed &= Check(Test.PC->IsCinematicMode(), "Suite 2: Direct PC InputKey without FInputSystem must not end cinematic");
		bPassed &= Check(!Test.PC->IsPauseMenuOpen(), "Suite 2: Escape via PC InputKey must not open PauseMenu during cinematic");
		bPassed &= Check(!Test.SubIntro->bFired, "Suite 2: Sub_Intro must not fire during cinematic");
		bPassed &= Check(Test.PC->GetStageElapsed() == 0.0f, "Suite 2: StageElapsed must remain 0.0 during cinematic");
		bPassed &= Check(Test.PC->GetRewindSampleCount() == 0, "Suite 2: No rewind samples may be recorded during cinematic");

		DestroyIntroTestWorld(Engine, Test);
		return bPassed;
	}

	// Suite 3: 걷기 -> 발소리 -> 1인칭 블렌드 -> 완료 -> Sub_Intro 자막 트리거 검증
	bool TestWalkFootstepsBlendAndSubIntro(UGameEngine& Engine, FPhysicsSystem& Physics, FBufferAudioPlatform& AudioOutput)
	{
		FIntroTestWorld Test;
		if (!Check(CreateIntroTestWorld(Engine, Physics, 1.0, Test), "Suite 3: CreateIntroTestWorld failed"))
			return false;

		// 테스트 월드에 BGM이 있다면 끄고 순수 발소리만 검증한다.
		for (UActorComponent* Comp : Test.PC->GetComponents())
			if (auto* Audio = Cast<UAudioComponent>(Comp))
				Audio->Stop();
		Engine.GetMainAudioDevice()->Update(true);
		AudioOutput.Render(BlockFrames * 4);

		const FVector StartLoc(-1345.0f, -640.0f, 320.0f);
		const FVector EndLoc(-1415.0f, -200.0f, 320.0f);

		ASkeletalMeshActor* Kurisu = FindFirstActorOfClass<ASkeletalMeshActor>(Test.World);
		bool bPassed = Check(Kurisu != nullptr, "Suite 3: Kurisu ASkeletalMeshActor must exist at start");
		if (!bPassed)
		{
			DestroyIntroTestWorld(Engine, Test);
			return false;
		}

		bool bSawKurisuMove = false;
		bool bSawFootstepAudio = false;
		bool bSawBlendStarted = false;
		bool bSawKurisuHiddenDuringBlend = false;
		bool bCompleted = false;
		float PrevDistToEnd = (StartLoc - EndLoc).Size();

		for (int32 Frame = 1; Frame <= 320; ++Frame)
		{
			StepWorld(Engine, Test.World);
			const float Elapsed = Frame * FixedDt;
			const std::vector<float> Mix = AudioOutput.Render();

			if (!Test.PC->IsCinematicMode())
			{
				bCompleted = true;
				break;
			}

			if (!Test.PCM->IsBlending() && Kurisu && !Test.World->IsPendingDestroy(Kurisu))
			{
				const FVector Pos = Kurisu->GetActorLocation();
				const float DistFromStart = (Pos - StartLoc).Size();
				const float DistToEnd = (Pos - EndLoc).Size();
				if (DistFromStart > 5.0f && DistToEnd < PrevDistToEnd)
					bSawKurisuMove = true;
				PrevDistToEnd = DistToEnd;

				// FootstepInterval(0.52s) 경과 후 걷는 동안 비무음 발소리 샘플이 나와야 한다.
				if (Elapsed >= 0.52f && !IsSilent(Mix))
					bSawFootstepAudio = true;
			}

			if (Test.PCM->IsBlending())
			{
				if (Test.PCM->LetterboxTarget == 0.0f)
					bSawBlendStarted = true;
				if (Kurisu && Kurisu->GetSkeletalMeshComponent() && Kurisu->GetSkeletalMeshComponent()->IsHiddenInGame())
					bSawKurisuHiddenDuringBlend = true;
			}
		}

		bPassed &= Check(bCompleted, "Suite 3: Intro cinematic must finish within 320 frames");
		bPassed &= Check(bSawKurisuMove, "Suite 3: Kurisu must walk from StartLocation toward EndLocation");
		bPassed &= Check(bSawFootstepAudio, "Suite 3: Non-silent footstep audio must play after FootstepInterval");
		bPassed &= Check(bSawBlendStarted, "Suite 3: First-person blend must start with LetterboxTarget == 0.0");
		bPassed &= Check(bSawKurisuHiddenDuringBlend, "Suite 3: Kurisu mesh must hide before blend finishes");
		bPassed &= VerifyCompletedCinematicState(Test, "Suite 3");

		StepWorld(Engine, Test.World);
		bPassed &= Check(Test.SubIntro->bFired, "Suite 3: Sub_Intro must fire on the tick after cinematic completes");

		DestroyIntroTestWorld(Engine, Test);
		return bPassed;
	}

	// Suite 4: Space / Escape 스킵 및 EndPlay / OnReload 중도 정리 검증
	bool TestSkipAndCleanup(UGameEngine& Engine, FPhysicsSystem& Physics)
	{
		bool bPassed = true;

		const auto RunKeySkipCase = [&](EKeyCode Key, std::string_view Label)
		{
			FIntroTestWorld Test;
			if (!Check(CreateIntroTestWorld(Engine, Physics, 1.0, Test), FString(Label) + ": CreateIntroTestWorld failed"))
				return false;

			for (int32 Frame = 0; Frame < 30; ++Frame)
				StepWorld(Engine, Test.World);

			bool bCasePassed = Check(Test.PC->IsCinematicMode(), FString(Label) + ": Must be in cinematic before skip");
			ClearInputState();
			FInputSystem::OnKeyDown(static_cast<int>(Key));
			Test.PC->InputKey(static_cast<int32>(Key), true, nullptr);
			StepWorld(Engine, Test.World);
			FInputSystem::OnKeyUp(static_cast<int>(Key));
			Test.PC->InputKey(static_cast<int32>(Key), false, nullptr);

			bCasePassed &= VerifyCompletedCinematicState(Test, Label);
			DestroyIntroTestWorld(Engine, Test);
			return bCasePassed;
		};

		bPassed &= RunKeySkipCase(EKeyCode::Space, "Suite 4A (Space skip)");
		bPassed &= RunKeySkipCase(EKeyCode::Escape, "Suite 4B (Escape skip)");

		// Suite 4C: 중도 EndPlay 정리
		{
			FIntroTestWorld Test;
			if (!Check(CreateIntroTestWorld(Engine, Physics, 1.0, Test), "Suite 4C: CreateIntroTestWorld failed"))
				return false;
			for (int32 Frame = 0; Frame < 30; ++Frame)
				StepWorld(Engine, Test.World);

			Test.IntroActor->EndPlay();
			FLuaBindings::FlushPendingDestroy(Test.World);
			bPassed &= VerifyCompletedCinematicState(Test, "Suite 4C (EndPlay cleanup)");
			DestroyIntroTestWorld(Engine, Test);
		}

		// Suite 4D: 중도 OnReload 정리
		{
			FIntroTestWorld Test;
			if (!Check(CreateIntroTestWorld(Engine, Physics, 1.0, Test), "Suite 4D: CreateIntroTestWorld failed"))
				return false;
			for (int32 Frame = 0; Frame < 30; ++Frame)
				StepWorld(Engine, Test.World);

			Test.ScriptComp->CallScript("OnReload", nullptr);
			FLuaBindings::FlushPendingDestroy(Test.World);
			bPassed &= VerifyCompletedCinematicState(Test, "Suite 4D (OnReload cleanup)");
			DestroyIntroTestWorld(Engine, Test);
		}

		return bPassed;
	}

	// Suite 5: VF_00_PrologueHub.scene 배치 및 MainMenu 게임 시작 플래그 설정 검증
	bool TestSceneAndMainMenuIntegrity(UGameEngine& Engine, FPhysicsSystem& Physics)
	{
		bool bPassed = true;

		// 5A. VF_00_PrologueHub.scene JSON 무결성
		{
			const fs::path ScenePath = FPaths::ProjectScenesDir() / "VF_00_PrologueHub.scene";
			std::ifstream File(ScenePath);
			if (!Check(File.is_open(), "Suite 5A: Failed to open VF_00_PrologueHub.scene"))
				return false;

			nlohmann::json Scene;
			File >> Scene;

			const auto& Actors = Scene.at("World").at("PersistentLevel").at("Actors");
			bool bFoundIntroActor = false;
			bool bFoundSubIntro = false;

			for (const auto& Actor : Actors)
			{
				const std::string Name = Actor.value("Name", "");
				if (Name == "IntroCinematicActor")
				{
					for (const auto& Comp : Actor.at("Components"))
					{
						if (Comp.value("Class", "") == "UScriptComponent" &&
							Comp.at("Properties").value("ScriptPath", "") == "Content/Scripts/IntroCinematic.lua")
						{
							bFoundIntroActor = true;
							break;
						}
					}
				}
				else if (Name == "Sub_Intro" && Actor.value("Class", "") == "ASubtitleTriggerActor")
				{
					for (const auto& Comp : Actor.at("Components"))
					{
						if (Comp.value("Class", "") == "UBoxComponent")
						{
							const auto& Props = Comp.at("Properties");
							const auto& Extent = Props.at("BoxExtent");
							const auto& Transform = Props.at("Transform");
							const auto& Loc = Transform.at("Location");
							const auto& Scale = Transform.at("Scale");

							const float HalfX = Extent.at("X").get<float>() * Scale.at("X").get<float>();
							const float HalfY = Extent.at("Y").get<float>() * Scale.at("Y").get<float>();
							const float HalfZ = Extent.at("Z").get<float>() * Scale.at("Z").get<float>();
							const float CenterX = Loc.at("X").get<float>();
							const float CenterY = Loc.at("Y").get<float>();
							const float CenterZ = Loc.at("Z").get<float>();

							constexpr float TargetX = -1415.0f;
							constexpr float TargetY = -200.0f;
							constexpr float TargetZ = 420.0f;
							const bool bContains =
								TargetX >= CenterX - HalfX && TargetX <= CenterX + HalfX &&
								TargetY >= CenterY - HalfY && TargetY <= CenterY + HalfY &&
								TargetZ >= CenterZ - HalfZ && TargetZ <= CenterZ + HalfZ;
							bFoundSubIntro = bContains;
						}
					}
				}
			}

			bPassed &= Check(bFoundIntroActor,
				"Suite 5A: VF_00_PrologueHub.scene must contain IntroCinematicActor with IntroCinematic.lua");
			bPassed &= Check(bFoundSubIntro,
				"Suite 5A: Sub_Intro bounds must contain arrival location (-1415, -200, 420)");
		}

		// 5B. MainMenu Start 버튼 클릭 시 PlayIntroCinematic == 1.0 및 VF_00_PrologueHub 전환 요청 검증
		{
			FWorldContext& Context = Engine.CreateNewWorldContext(EWorldType::Game);
			UGameInstance* GI = NewObject<UGameInstance>();
			UWorld* MenuWorld = UWorld::CreateWorld(EWorldType::Game, false, FName("MainMenuTestWorld"), &Physics);
			if (!Check(GI && MenuWorld, "Suite 5B: Failed to create MainMenu test world"))
				return false;

			GI->SetWorldContext(&Context);
			Context.SetCurrentWorld(MenuWorld);
			Context.GameViewport = MakeShared<FGameViewportClient>();
			Context.GameViewport->Init(Context, &Engine);

			UMainMenuWidget* Menu = NewObject<UMainMenuWidget>();
			Menu->SetOwningWorld(MenuWorld);
			Menu->AddToViewport();

			UMainMenuButton* StartButton = nullptr;
			if (UPanelWidget* Root = Menu->GetRootWidget())
			{
				for (UWidget* Child : Root->GetChildren())
				{
					if (auto* Button = Cast<UMainMenuButton>(Child))
					{
						StartButton = Button;
						break; // UMainMenuWidget::NativeConstruct가 "게임 시작" 버튼을 가장 먼저 추가한다.
					}
				}
			}

			bPassed &= Check(StartButton != nullptr && static_cast<bool>(StartButton->OnClicked),
				"Suite 5B: MainMenu Start button must exist with OnClicked handler");
			if (StartButton && StartButton->OnClicked)
			{
				StartButton->OnClicked();
				bPassed &= Check(GI->GetValue("PlayIntroCinematic", 0.0) == 1.0,
					"Suite 5B: Clicking Start must set PlayIntroCinematic = 1.0");
				bPassed &= Check(Context.TravelURL.Map.find("VF_00_PrologueHub") != FString::npos,
					"Suite 5B: Clicking Start must queue travel to VF_00_PrologueHub");
			}

			Menu->Destroy();
			Engine.DestroyWorldContext(MenuWorld);
		}

		return bPassed;
	}
}

int wmain(int Argc, wchar_t* Argv[])
{
	FPlatformTime::InitTiming();
	if (!Check(Argc == 2, "Usage: IntroCinematicTests <path-to-MyProject.kproject>"))
		return 1;
	if (!Check(FPaths::InitEngineDir() && FPaths::SetProject(Argv[1]),
		"Test project and engine resources must be available"))
		return 1;

	TUniquePtr<FRenderDevice> RenderDevice = MakeUnique<FRenderDevice>();
	if (!Check(RenderDevice && RenderDevice->GetDevice(), "Headless D3D11 device must initialize"))
		return 1;
	RenderCommand::Init(RenderDevice.get());
	UAssetManager::Init({});

	FPhysicsSystem Physics;
	if (!Check(Physics.Init(), "Physics SDK must initialize for headless worlds"))
		return 1;

	TUniquePtr<UGameEngine> Engine(NewObject<UGameEngine>());
	if (!Check(Engine != nullptr, "Engine object must be available"))
		return 1;
	GEngine = Engine.get();

	auto Platform = MakeUnique<FBufferAudioPlatform>();
	FBufferAudioPlatform* AudioOutput = Platform.get();
	Engine->InitializeAudioDevice(std::move(Platform));
	if (!Check(Engine->GetMainAudioDevice() != nullptr, "In-memory audio device must initialize"))
		return 1;

	FLuaScriptManager::Get().bEnableHotReload = false;

	bool bPassed = true;
	bPassed &= TestTriggerOneShotAndBranching(*Engine, Physics);
	bPassed &= TestFrameZeroAndCinematicIsolation(*Engine, Physics);
	bPassed &= TestWalkFootstepsBlendAndSubIntro(*Engine, Physics, *AudioOutput);
	bPassed &= TestSkipAndCleanup(*Engine, Physics);
	bPassed &= TestSceneAndMainMenuIntegrity(*Engine, Physics);

	// 반드시 모든 월드 정리 이후에 Lua/오디오/에셋/렌더 디바이스를 종료한다.
	FLuaScriptManager::Get().Shutdown();
	Engine->ShutdownAudioDevice();
	UAssetManager::Shutdown();
	FRenderResourceManager::Shutdown();
	Engine.reset();
	GEngine = nullptr;
	Physics.Shutdown();
	RenderCommand::Init(nullptr);
	RenderDevice->Shutdown();
	RenderDevice.reset();

	if (bPassed)
		std::cout << "All IntroCinematic tests passed.\n";
	return bPassed ? 0 : 1;
}

// LaunchEngineLoop.obj가 참조하는 엔트리포인트 헬퍼 (헤드리스 테스트에서는 wmain만 사용)
std::filesystem::path ResolveProjectFile(HINSTANCE, const std::filesystem::path& FromCommandLine)
{
	return FromCommandLine;
}
