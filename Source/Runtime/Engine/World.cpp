#include "EnginePCH.h"
#include "Navigation/NavigationSystem.h"
#include "Render/LineBatcher.h"
#include "Render/TriangleBatcher.h"
#include "World.h"
#include "Level.h"

#include "Core/EngineStatics.h"
#include "Physics/PhysicsStats.h"
#include "GameFramework/Actor/StaticMeshActor.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Engine/GameSettings.h"
#include "Core/Misc/Paths.h"
#include "GameFramework/SpringArmComponent.h"
#include "Input/InputSystem.h"

#include "UObject/UObjectIterator.h"

#include "Collision/Ray.h"
#include "Components/BillboardComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/ExponentialHeightFogComponent.h"

#include "Components/StaticMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"

#include "Math/Frustum.h"
#include "Math/BVH.h"

#include <algorithm>
#include <span>
#include <unordered_map>
#include <vector>

#include "Core/Stats/LightweightStats.h"
#include "Core/Stats/EditorStats.h"
#include "Core/Async/TaskPool.h"
#include "Render/ObjectConstants.h"

#include "UObject/UObjectGlobals.h"

#include "Script/LuaBindings.h"
#include "Physics/Collision.h"
#include "Physics/PhysScene.h"
#include "Physics/PhysicsSystem.h"
#include "Physics/PhysicsAsset.h"
#include "Physics/Cloth/ClothScene.h"
#include "Engine/Engine.h"
#include "Launch/LaunchEngineLoop.h"
#include "Components/ShapeComponent.h"

#include "GameFramework/WorldSettings.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerStart.h"

#include "Render/SkeletalMesh.h"

#include <array>

namespace
{
	UWorld::FOnWorldActorDestroyed GWorldActorDestroyedCallback;

	inline void WritePerObjectConstants(uint8* Dest, const FMatrix& LocalToWorld, const FMatrix& WorldToLocal, bool bReceiveShadow)
	{
		FPerObjectConstants Constants{};
		Constants.World = LocalToWorld;
		Constants.NormalMatrix = WorldToLocal.GetTransposed();
		Constants.ShadowFlags.X = bReceiveShadow ? 1.0f : 0.0f;
		std::memcpy(Dest, &Constants, sizeof(Constants));
	}
}

void UWorld::InitializeClothScene()
{
	const bool bSupportsCloth =
	    WorldType == EWorldType::PIE ||
	    (WorldType == EWorldType::EditorPreview && bPreviewClothEnabled);

	if (ClothScene || !bSupportsCloth || !GEngine)
		return;

	auto* ClothSystem = GEngine->GetEngineLoop().GetClothSystem();
	if (!ClothSystem)
		return;

	auto NewScene = MakeUnique<FClothScene>();
	if (!NewScene->Init(*ClothSystem))
	{
		KRS_LOG(Error, "[Cloth] Failed to create PIE solver.");
		return;
	}

	ClothScene = std::move(NewScene);
}

DECLARE_CYCLE_STAT("Actor Tick", STAT_ActorTick);                      // Actor 틱 측정
DECLARE_CYCLE_STAT("Update All Transforms", STAT_UpdateAllTransforms); // 각 Transform의 Update 시간 측정

UWorld::UWorld()
    : CoroutineScheduler(*this)
{
}

UWorld::~UWorld()
{
	// 종료 시 UObject 일괄 정리에서 이미 삭제됐으면 검색 결과는 nullptr이다.
	delete GetNavigationSystem();
}

UNavigationSystemV1* UWorld::GetNavigationSystem() const
{
	return FindObjectFast<UNavigationSystemV1>(const_cast<UWorld*>(this), FName("NavigationSystem"));
}

bool UWorld::Init(FPhysicsSystem* PhysicsSystem)
{
	if (!PhysicsSystem)
		PhysicsSystem = GEngine ? GEngine->GetEngineLoop().GetPhysicsSystem() : nullptr;
	if (!PhysicsSystem)
	{
		KRS_LOG(Error, "[Physics] Cannot initialize a world without the engine physics SDK.");
		return false;
	}
	PhysicsScene = MakeUnique<FPhysScene>();
	if (!PhysicsScene->Init(*PhysicsSystem))
	{
		PhysicsScene.reset();
		return false;
	}
	InitializeClothScene();

	// Spawn Actor로 카메라 생성하고 세팅하기
	PersistentLevel = NewObject<ULevel>(this);

	if (!PersistentLevel)
	{
		KRS_LOG(Error, "Failed to create PersistentLevel");
		return false;
	}

	// 레벨 연결
	PersistentLevel->SetWorld(this);
	Levels.Add(PersistentLevel);
	CurrentLevel = PersistentLevel;
	NewObject<UNavigationSystemV1>(this, FName("NavigationSystem"), EObjectFlags::RF_Transient);

	// 카메라 생성
	CreateMainCamera();

	if (RenderCommand::IsInitialized())
	{
		// 디버그 선 도구를 만든다. FLineBatcher::Init의 렌더러 인자는 쓰이지 않는다.
		LineBatcher = MakeUnique<FLineBatcher>();
		if (!LineBatcher->Init(nullptr, this))
			KRS_LOG(Error, "Failed to initialize LineBatcher");

		TriangleBatcher = MakeUnique<FTriangleBatcher>();
		if (!TriangleBatcher->Init())
			KRS_LOG(Error, "Failed to initialize TriangleBatcher");
	}

	return true;
}

AActor* UWorld::DuplicateActor(AActor* Source)
{
	if (!Source || bBegunPlay)
		return nullptr;

	// WorldSettings는 레벨마다 하나만 둬야 하므로 복사하지 않는다.
	if (Cast<AWorldSettings>(Source))
		return nullptr;

	FObjectDuplicationParameters Params(Source, PersistentLevel);
	Params.DestName = MakeUniqueObjectName(PersistentLevel, Source->GetClass(), Source->GetFName());
	AActor* Copy = Cast<AActor>(StaticDuplicateObjectEx(Params));
	if (!Copy)
		return nullptr;
	Copy->World = this;
	Copy->Level = PersistentLevel;
	PersistentLevel->AddActor(Copy);
	Copy->RegisterAllComponents();
	return Copy;
}

AActor* UWorld::SpawnActor(UClass* Class, FName InName, const FTransform* Transform)
{
	auto Actor = CreateDeferredActor(Class, InName, Transform);
	AActor* Result = Actor.get();
	if (Result)
		FinishSpawningActor(std::move(Actor));
	return Result;
}

TUniquePtr<AActor> UWorld::CreateDeferredActor(UClass* Class, FName InName, const FTransform* Transform)
{
	if (!Class)
		return nullptr;

	if (!Class->IsChildOf(AActor::StaticClass()))
		return nullptr;

	// 월드를 파괴하는 도중에 액터를 생성하면 무시한다
	if (bIsTearingDown)
	{
		KRS_LOG(Warning, "SpawnActor : world is tearing down. Class = {}", Class->Name);
		return nullptr;
	}

	// 1. ObjectFactory로 Actor 생성
	AActor* NewActor = NewObject<AActor>(PersistentLevel, Class, InName);

	if (!NewActor)
	{
		KRS_LOG(Error, "SpawnActor : Failed to create Actor");
		return nullptr;
	}

	// 2. Actor에 World/Level 연결
	NewActor->World = this;
	NewActor->Level = PersistentLevel;

	// 3. Transform 적용
	const FTransform SpawnTransform = Transform ? *Transform : FTransform::Identity;

	if (NewActor->GetRootComponent())
	{
		NewActor->GetRootComponent()->SetTransform(SpawnTransform);
	}

	// 4. Level->Actors에 등록한 뒤 컴포넌트를 월드에 연결한다.
	return TUniquePtr<AActor>(NewActor);
}

void UWorld::FinishSpawningActor(TUniquePtr<AActor> Actor)
{
	if (!Actor || Actor->GetWorld() != this)
		return;
	AActor* NewActor = Actor.release();
	PersistentLevel->AddActor(NewActor);
	NewActor->RegisterAllComponents();

	// 월드가 재생 중일 때 생성된 액터만 별도 BeginPlay 대기열에 넣는다.
	if (bBegunPlay)
		BeginPlayList.Enqueue(NewActor);
}

void UWorld::Tick(float RealDeltaTime)
{
	bIsTicking = true;

	// Hit Stop 시간 흐름
	if (HitStopTimeRemaining > 0.0f)
	{
		HitStopTimeRemaining = std::max(HitStopTimeRemaining - RealDeltaTime, 0.0f);
	}

	const float DeltaTime = RealDeltaTime * GetEffectiveTimeDilation();
	RealTimeSeconds += RealDeltaTime;
	++TickCount;

	// World 시간 흐름
	if (!bIsPaused)
	{
		TimeSeconds += DeltaTime;
	}

	// 모든 SceneComponent의 Transform 갱신
	{
		SCOPE_CYCLE_COUNTER(STAT_UpdateAllTransforms);
		Scene.UpdateAllTransforms();
	}

	if (IsGameWorld())
	{
		bDeferSkinnedMeshUpdates = true;
		GameWorldTick(DeltaTime);
		bDeferSkinnedMeshUpdates = false;
		FlushSkinnedMeshRenderUpdates();
	}

	if (WorldType == EWorldType::Editor)
	{
		EditorWorldTick(DeltaTime);
	}

	if (WorldType == EWorldType::EditorPreview)
	{
		PreviewWorldTick(DeltaTime);
	}

	// 월드 Tick에서 변경된 변환과 바운드를 렌더링 전에 반영합니다.
	{
		SCOPE_CYCLE_COUNTER(STAT_UpdateAllTransforms);
		Scene.UpdateAllTransforms();
	}

	// Tick 안의 모든 순회(틱 함수, 오브젝트 이터레이터, 오버랩 콜백)가 끝났으므로 이제 해제해도 안전하다.
	bIsTicking = false;
	FlushPendingDestroyActors();
}

void UWorld::QueueSkinnedMeshRenderUpdate(USkinnedMeshComponent* Component)
{
	if (Component)
		PendingSkinnedMeshUpdates.Add(Component);
}

void UWorld::DequeueSkinnedMeshRenderUpdate(USkinnedMeshComponent* Component)
{
	for (int32 Index = PendingSkinnedMeshUpdates.Num() - 1; Index >= 0; --Index)
		if (PendingSkinnedMeshUpdates[Index] == Component)
			PendingSkinnedMeshUpdates.RemoveAt(Index, 1);
}

void UWorld::RegisterClothComponent(USkeletalMeshComponent& Component)
{
	if (WorldType == EWorldType::EditorPreview && !bPreviewClothEnabled)
		return;

	if (!ClothScene || !Component.IsRegistered() ||
	    Component.GetWorld() != this || !Component.GetMeshObject())
	{
		return;
	}

	const USkeletalMesh* Mesh = Component.GetSkeletalMesh();
	if (!Mesh)
		return;

	for (const auto& Entry : RegisteredClothComponents)
	{
		if (Entry.Component == &Component)
			return;
	}

	FRegisteredClothComponent Entry;
	Entry.Component = &Component;

	for (const auto& Binding : Mesh->GetClothingBindings())
	{
		if (Binding.RenderLOD != 0)
			continue;

		const auto* Data = Mesh->FindClothingLOD(0, Binding.SectionIndex);
		const auto* Clothing = Mesh->GetClothingAsset(Binding.ClothingAssetIndex);
		if (!Data || !Clothing)
			continue;

		FRegisteredClothSection Section;
		Section.SectionIndex = Binding.SectionIndex;
		Section.Config = Clothing->Config;

		if (Clothing->bUsePhysicsAssetCollision)
		{
			if (const UPhysicsAsset* Asset = Component.GetPhysicsAsset())
			{
				auto* Physics = PhysicsScene ? PhysicsScene->GetPhysics() : nullptr;
				Section.CollisionBinding =
				    BuildClothCollisionBinding(Component, *Asset, Physics);

				const auto& Collision = Section.CollisionBinding;
				KRS_LOG(Info, "[Cloth] {} section {}: {} Spheres, {} capsules, "
				              "{} planes, {} hulls, {} skipped shapes",
				        Component.GetName(), Section.SectionIndex,
				        Collision.LocalSpheres.Num(), Collision.CapsuleIndices.Num() / 2,
				        Collision.LocalPlanes.Num(), Collision.ConvexMasks.Num(),
				        Collision.NumSkippedShapes);
			}
		}
		RefreshClothSectionInstance(Component, Section, Data);
		Entry.Sections.Add(std::move(Section));
	}

	if (!Entry.Sections.IsEmpty())
		RegisteredClothComponents.Add(std::move(Entry));
}

void UWorld::UnregisterClothComponent(USkeletalMeshComponent& Component)
{
	for (int32 Index = 0; Index < RegisteredClothComponents.Num(); ++Index)
	{
		const auto& Entry = RegisteredClothComponents[Index];
		if (Entry.Component != &Component)
			continue;

		if (ClothScene)
		{
			for (const auto& Section : Entry.Sections)
			{
				if (Section.InstanceId != 0)
					ClothScene->RemoveCloth(Section.InstanceId);
			}
		}

		RegisteredClothComponents.RemoveAtSwap(Index);
		Component.ClearClothPositions();
		return;
	}
}

bool UWorld::RequestClothReset(const USkeletalMeshComponent& Component)
{
	if (!IsGameWorld() || !HasBegunPlay() || !ClothScene || Component.GetWorld() != this)
		return false;

	for (auto& Entry : RegisteredClothComponents)
	{
		if (Entry.Component != &Component)
			continue;

		bool bRequested = false;
		for (auto& Section : Entry.Sections)
		{
			if (Section.InstanceId != 0)
			{
				Section.bNeedsReset = true;
				bRequested = true;
			}
		}
		return bRequested;
	}

	return false;
}

bool UWorld::SetPreviewClothEnabled(
    USkeletalMeshComponent& Component, bool bEnabled)
{
	if (WorldType != EWorldType::EditorPreview || Component.GetWorld() != this)
		return false;

	bPreviewClothEnabled = bEnabled;
	if (!bEnabled)
	{
		UnregisterClothComponent(Component); // 기존 함수가 렌더 변형도 지움
		return true;
	}

	InitializeClothScene();
	if (!ClothScene)
	{
		bPreviewClothEnabled = false;
		return false;
	}

	RegisterClothComponent(Component);
	return true;
}

const UWorld::FRegisteredClothSection* UWorld::FindPreviewClothSection(
    const USkeletalMeshComponent& Component, int32 SectionIndex) const
{
	if (WorldType != EWorldType::EditorPreview || !bPreviewClothEnabled || !ClothScene)
		return nullptr;

	for (const auto& Entry : RegisteredClothComponents)
	{
		if (Entry.Component != &Component)
			continue;

		for (const auto& Section : Entry.Sections)
		{
			if (Section.SectionIndex == SectionIndex && Section.InstanceId != 0)
				return &Section;
		}
		break;
	}

	return nullptr;
}

TArray<FVector> UWorld::ReadPreviewClothPositions(
    const USkeletalMeshComponent& Component, int32 SectionIndex, FMatrix* OutClothToWorld) const
{
	const auto* Section = FindPreviewClothSection(Component, SectionIndex);
	TArray<FVector> Positions;
	if (Section && Section->bInputsReady && !Section->bNeedsReset &&
	    ClothScene->ReadClothPositions(Section->InstanceId, Positions) && OutClothToWorld)
		*OutClothToWorld = Section->CollisionToWorld;
	return Positions;
}

bool UWorld::GetPreviewClothVirtualParticles(
    const USkeletalMeshComponent& Component, int32 SectionIndex,
    TSharedPtr<const FClothVirtualParticleData>& OutSamples) const
{
	const auto* Section = FindPreviewClothSection(Component, SectionIndex);
	OutSamples = Section ? ClothScene->GetAppliedVirtualParticles(Section->InstanceId) : nullptr;
	return Section != nullptr;
}

void UWorld::DrawClothCollisionDebug(FLineBatcher& Lines,
                                     const USkeletalMeshComponent* Component,
                                     int32 SectionIndex) const
{
	if (!ClothScene)
		return;

	for (const auto& Entry : RegisteredClothComponents)
	{
		if (Component && Entry.Component != Component)
			continue;

		for (const auto& Section : Entry.Sections)
		{
			if (Section.bInputsReady && !Section.bNeedsReset &&
			    (SectionIndex == INDEX_NONE || Section.SectionIndex == SectionIndex))
			{
				DrawClothCollisionFrame(Lines, Section.CollisionFrame, Section.CollisionToWorld);
			}
		}
	}
}

void UWorld::FlushSkinnedMeshRenderUpdates()
{
	// 보내는 도중 큐가 바뀌어도 안전하게, 목록을 먼저 넘겨받는다.
	TArray<USkinnedMeshComponent*> Pending = PendingSkinnedMeshUpdates;
	PendingSkinnedMeshUpdates.Empty();
	for (USkinnedMeshComponent* Component : Pending)
		Component->FlushQueuedRenderUpdate();
}

bool UWorld::RefreshClothSectionInstance(
    const USkeletalMeshComponent& Component,
    FRegisteredClothSection& Section,
    const FClothingLODData* Data)
{
	const uint64 Revision = Data ? Data->PinLayoutRevision : 0;
	if (Section.LastAttemptedPinLayoutRevision == Revision)
		return Section.InstanceId != 0;

	if (Section.InstanceId != 0)
		ClothScene->RemoveCloth(Section.InstanceId);

	Section.InstanceId = 0;
	Section.LastAttemptedPinLayoutRevision = Revision;
	Section.bInputsReady = false;
	Section.bNeedsReset = true;

	if (!Data)
		return false;

	const bool bHasFreeVertex = std::any_of(
	    Data->MaxDistances.begin(), Data->MaxDistances.end(),
	    [](float Distance)
	    { return Distance > 0.0f; });

	if (!bHasFreeVertex)
		return false;

	const uint64 NewInstanceId = NextClothInstanceId++;
	if (!ClothScene->AddClothingMesh(NewInstanceId, *Data, Section.Config))
	{
		KRS_LOG(Warning, "[Cloth] {}: failed to create instance for section {}.",
		        Component.GetName(), Section.SectionIndex);
		return false;
	}

	Section.InstanceId = NewInstanceId;
	return true;
}

void UWorld::AddRenderedViewLocation(const FVector& ViewLocation)
{
	// 새 Tick 뒤 첫 기록이면 직전 프레임 목록을 버리고 이번 프레임 것으로 다시 모은다
	if (ViewLocationsTickCount != TickCount)
	{
		ViewLocationsRenderedLastFrame.Empty();
		ViewLocationsTickCount = TickCount;
	}
	if (ViewLocationsRenderedLastFrame.Num() < MaxRenderedViewLocations)
	{
		ViewLocationsRenderedLastFrame.Add(ViewLocation);
	}
}

void UWorld::GameWorldTick(float DeltaTime)
{
	// 새로운 Actor들의 BeginPlay 실행
	while (!BeginPlayList.IsEmpty())
	{
		AActor* Actor = BeginPlayList.Peek();
		BeginPlayList.Dequeue();

		if (Actor)
		{
			Actor->BeginPlay();
		}
	}

	// 일시 정지 상태라면, 스킵
	if (bIsPaused)
	{
		return;
	}

	// 모든 Actor를 도는 대신 등록된 Tick 함수만 실행한다
	{
		SCOPE_CYCLE_COUNTER(STAT_ActorTick);
		TickTaskManager.RunTickGroup(ETickingGroup::PrePhysics, DeltaTime);
		TickTaskManager.RunTickGroup(ETickingGroup::DuringPhysics, DeltaTime);
	}
	// 모든 결과를 회수한 뒤 PostPhysics(스프링 암 등)를 실행한다.
	if ((bBegunPlay || bPreviewPhysicsEnabled) && PhysicsScene)
	{
		SCOPE_CYCLE_COUNTER(PhysicsStats::STAT_PhysicsSimulation);
		PhysicsScene->Tick(DeltaTime);
	}
	{
		SCOPE_CYCLE_COUNTER(STAT_ActorTick);
		TickTaskManager.RunTickGroup(ETickingGroup::PostPhysics, DeltaTime);
		TickTaskManager.RunTickGroup(ETickingGroup::PostUpdateWork, DeltaTime);
	}

	// 코루틴 Tick
	CoroutineScheduler.Tick(DeltaTime);

	// Overlap 처리. 도형(ShapeComponent)을 포함한 모든 물리 바디를 Scene Query로 판정한다.
	UpdatePhysicsOverlaps();

	// Lua Script 제거 처리
	FLuaBindings::FlushPendingDestroy(this);

	TickCloth(DeltaTime);

	// 플레이어 카메라 업데이트
	if (PlayerController)
	{
		PlayerController->UpdateCameraManager(DeltaTime);
	}
}

void UWorld::EditorWorldTick(float DeltaTime)
{
	// Editor World에서 실행

	// 에디터 월드에서도 파티클 시뮬레이션은 틱이 돌아야 한다 (게임 Tick이 없으므로 직접 호출)
	for (TObjectIterator<UParticleSystemComponent> Comp; Comp; ++Comp)
	{
		// 다른 월드(PIE, 프리뷰) 소속이거나 등록 안 된 컴포넌트는 제외 (PIE 컴포넌트 이중 Tick 방지)
		if (!Comp || !Comp->IsRegistered() || Comp->GetWorld() != this)
		{
			continue;
		}
		Comp->TickComponent(DeltaTime);
	}

	// 스프링 암 컴포넌트도 에디터에서 틱이 돌아야 한다
	for (TObjectIterator<USpringArmComponent> Comp; Comp; ++Comp)
	{
		if (!Comp || !Comp->IsRegistered() || Comp->GetWorld() != this)
		{
			continue;
		}

		Comp->UpdateInEditor();
	}

	for (TObjectIterator<UDecalComponent> Comp; Comp; ++Comp)
	{
		if (!Comp || !Comp->IsRegistered() || Comp->GetWorld() != this)
		{
			continue;
		}
		Comp->UpdateInEditor();
	}
}

void UWorld::PreviewWorldTick(float DeltaTime)
{
	// 스킨드 메시 컴포넌트의 본이 수정되면 갱신되어야 함
	for (TObjectIterator<USkinnedMeshComponent> Comp; Comp; ++Comp)
	{
		if (!Comp || !Comp->IsRegistered() || Comp->GetWorld() != this)
		{
			continue;
		}

		Comp->TickComponent(DeltaTime);
	}

	// 미리보기 물리(물리 에셋 에디터 Simulate): 컴포넌트 Tick이 키네마틱 바디를 포즈로 옮긴 뒤 한 번 진행한다.
	// 결과는 FPhysScene이 SyncComponentToRBPhysics로 본 포즈에 되돌려 쓴다.
	if (bPreviewPhysicsEnabled && PhysicsScene && !bIsPaused)
	{
		SCOPE_CYCLE_COUNTER(PhysicsStats::STAT_PhysicsSimulation);
		PhysicsScene->Tick(DeltaTime);
	}

	TickCloth(DeltaTime);

	for (TObjectIterator<UParticleSystemComponent> Comp; Comp; ++Comp)
	{
		// 다른 월드(PIE, 프리뷰) 소속이거나 등록 안 된 컴포넌트는 제외 (PIE 컴포넌트 이중 Tick 방지)
		if (!Comp || !Comp->IsRegistered() || Comp->GetWorld() != this)
		{
			continue;
		}
		Comp->TickComponent(DeltaTime);
	}
}

void UWorld::ClearWorld()
{
	if (UNavigationSystemV1* NavigationSystem = GetNavigationSystem())
		NavigationSystem->Clear();

	// 지연 삭제 대기 중인 액터는 이미 레벨에서 빠져 있으므로 따로 해제한다.
	FlushPendingDestroyActors();

	EndPlay();

	// BeginPlay 대기 중인 Actor 제거
	while (!BeginPlayList.IsEmpty())
	{
		BeginPlayList.Dequeue();
	}

	// 레벨 액터를 메인 카메라로 쓰고 있었다면 ClearActors가 지운 뒤 댕글링이 되므로 기본 카메라로 되돌린다.
	if (MainCamera && MainCamera->GetLevel())
	{
		MainCamera = nullptr;
		CreateMainCamera();
	}

	for (ULevel* Level : Levels)
	{
		for (AActor* Actor : Level->Actors)
		{
			if (!Actor)
				continue;
			if (Actor->HasBegunPlay())
				Actor->EndPlay();
			Actor->UnregisterAllComponents();
			Actor->RegisterAllActorTickFunctions(false);

			// DestroyActor와 마찬가지로 에디터 등 외부 구독자가 포인터를 정리할 기회를 준다.
			if (GWorldActorDestroyedCallback)
			{
				GWorldActorDestroyedCallback(this, Actor);
			}
		}
		Level->ClearActors();
	}
	// 액터 EndPlay에서 새로 등록한 작업까지 최종 정리한다.
	CoroutineScheduler.Reset();
	// 프록시와 틱 등록은 위 루프에서 액터마다 delete 전에 이미 풀었다. 여기서는 그 경로로 빠지지 않고
	// FScene에 남은 프록시를 마저 비운다. 남겨 두면 지워진 컴포넌트를 가리키는 프록시가 다음 프레임에 터진다.
	Scene.RemoveAllLights();
	Scene.RemoveAllDecals();
	Scene.RemoveAllPrimitives();
	KRS_LOG(Info, "ClearWorld : {} actors remain", PersistentLevel->GetActorNum());
}

void UWorld::DestroyWorld()
{
	// 이미 파괴 중이라면 스킵
	if (bIsTearingDown)
		return;

	// 파괴 플래그를 true로 지정
	bIsTearingDown = true;

	// 월드 내의 모든 액터/컴포넌트, 씬 프록시등을 정리한다.
	ClearWorld();

	// ClearWorld가 끝나면 MainCamera는 레벨에 속하지 않은 카메라이므로 직접 지운다.
	ACameraActor* Camera = MainCamera;
	SetMainCamera(nullptr);
	delete Camera;

	// 모든 레벨들을 할당 해제.
	for (ULevel* Level : Levels)
		delete Level;

	Levels.Reset();
	PersistentLevel = nullptr;
	CurrentLevel = nullptr;
}

// 메인 카메라 생성
void UWorld::CreateMainCamera()
{
	if (MainCamera)
		return;

	MainCamera = NewObject<ACameraActor>();

	if (!MainCamera)
	{
		KRS_LOG(Error, "Failed to create MainCamera");
		return;
	}

	MainCamera->World = this;
	MainCamera->Level = nullptr;
	MainCamera->GetCameraComponent()->SetExternalInputManaged(false);
	MainCamera->GetCameraComponent()->SetRelativeLocation(FVector(-500.0f, -500.0f, 500.0f));

	// 메인 카메라는 Level에 속하지 않아 BeginPlay를 거치지 않으므로 여기서 등록한다.
	MainCamera->RegisterAllActorTickFunctions(true);
}

void UWorld::SetMainCamera(ACameraActor* Camera)
{
	if (MainCamera == Camera)
		return;

	if (MainCamera)
		MainCamera->RegisterAllActorTickFunctions(false);

	MainCamera = Camera;

	if (MainCamera)
	{
		MainCamera->World = this;
		MainCamera->RegisterAllActorTickFunctions(true);
	}
}

int32 UWorld::GetActorNum()
{
	return PersistentLevel->GetActorNum();
}

AWorldSettings* UWorld::GetWorldSettings() const
{
	if (!PersistentLevel)
		return nullptr;

	AWorldSettings* Found = nullptr;
	for (AActor* Actor : PersistentLevel->GetActors())
	{
		AWorldSettings* Settings = Cast<AWorldSettings>(Actor);
		if (!Settings)
			continue;

		if (Found)
		{
			// 하나의 레벨에 여러개의 WorldSettings가 있으면 경고 표시
			// 이 경우, 처음으로 찾은 WorldSettings를 사용
			KRS_LOG(Warning, "Multiple WorldSettings found. Using '{}'", Found->GetName());
			break;
		}
		Found = Settings;
	}
	return Found;
}

AWorldSettings* UWorld::EnsureWorldSettings()
{
	if (AWorldSettings* Settings = GetWorldSettings())
		return Settings;

	return SpawnActor<AWorldSettings>();
}

float UWorld::GetGravityZ() const
{
	const AWorldSettings* Settings = GetWorldSettings();
	return Settings && Settings->bGlobalGravitySet ? Settings->GlobalGravityZ : -WorldGravity;
}

void UWorld::SetOnActorDestroyedCallback(FOnWorldActorDestroyed InCallback)
{
	GWorldActorDestroyedCallback = std::move(InCallback);
}

bool UWorld::IsPendingDestroy(const AActor* Actor) const
{
	return Actor && PendingDestroyActors.Contains(const_cast<AActor*>(Actor));
}

void UWorld::ReleaseWorldReferences(AActor* Actor)
{
	if (!Actor)
		return;

	// 컨트롤러가 사라질 폰을 계속 빙의하고 있지 않게 먼저 푼다. 폰이 아직 살아 있을 때 UnPossessed가 불린다.
	if (PlayerController && PlayerController->GetPawn() == Actor)
	{
		PlayerController->UnPossess();
	}
	if (PlayerPawn == Actor)
	{
		PlayerPawn = nullptr;
	}
	if (PlayerController == Actor)
	{
		PlayerController->ClearInputState();
		PlayerController->UnPossess();
		PlayerController = nullptr;
	}
	if (MainCamera == Actor)
	{
		// 렌더러는 메인 카메라가 항상 있다고 가정하므로 기본 카메라를 다시 만든다.
		MainCamera = nullptr;
		CreateMainCamera();
	}
	if (AuthorityGameMode == Actor)
	{
		AuthorityGameMode = nullptr;
	}
}

void UWorld::FlushPendingDestroyActors()
{
	if (PendingDestroyActors.IsEmpty())
		return;

	// 소멸자 안에서 다시 Destroy가 불려도 목록이 꼬이지 않게 옮겨 놓고 해제한다.
	TArray<AActor*> ToDelete = std::move(PendingDestroyActors);
	PendingDestroyActors.Reset();
	for (AActor* Actor : ToDelete)
	{
		delete Actor;
	}
}

bool UWorld::DestroyActor(AActor* Actor)
{
	if (!Actor)
		return false;

	if (Cast<AWorldSettings>(Actor) && GetWorldSettings() == Actor)
		return false;

	// 이번 Tick에 이미 정리된 액터. 두 번 EndPlay/delete되지 않게 막는다.
	if (IsPendingDestroy(Actor))
		return true;

	ULevel* Level = Actor->GetLevel();

	if (!Level)
		return false;

	if (ClothScene && ClothScene->RemoveCloth(Actor->GetUUID()))
	{
		KRS_LOG(Info, "[Cloth] Removed actor {}. Remaining cloths={}",
		        Actor->GetUUID(), ClothScene->GetClothCount());
	}

	// 1. BeginPlay 대기열에서 제거
	TQueue<AActor*> NewBeginPlayList;

	while (!BeginPlayList.IsEmpty())
	{
		AActor* PendingActor = BeginPlayList.Peek();
		BeginPlayList.Dequeue();

		if (PendingActor != Actor)
		{
			NewBeginPlayList.Enqueue(PendingActor);
		}
	}

	BeginPlayList = std::move(NewBeginPlayList);

	// 2. Level의 Actors에서 제거
	for (int32 i = Level->Actors.Num() - 1; i >= 0; --i)
	{
		if (Level->Actors[i] == Actor)
		{
			Level->Actors.RemoveAt(i, 1);
			break;
		}
	}

	FString ActorName = Actor->GetName();
	uint32 ActorUUID = Actor->GetUUID();

	ReleaseWorldReferences(Actor);

	if (Actor->HasBegunPlay())
		Actor->EndPlay();

	// 3. 프록시 제거
	Actor->UnregisterAllComponents();

	Actor->RegisterAllActorTickFunctions(false);

	// 에디터 등 외부 구독자가 댕글링 포인터를 남기지 않도록 실제 메모리 해제 직전에 통지
	if (GWorldActorDestroyedCallback)
	{
		GWorldActorDestroyedCallback(this, Actor);
	}

	// 4. Actor 삭제. Tick 중이면 호출자(자기 Tick, 오버랩 콜백, 이터레이터 루프)가
	// 아직 이 포인터를 들고 있을 수 있으므로 메모리 해제만 Tick 끝으로 미룬다.
	if (bIsTicking)
	{
		PendingDestroyActors.Add(Actor);
	}
	else
	{
		delete Actor;
	}

	KRS_LOG(Info, "Destroy Actor : {} UUID {}", ActorName, ActorUUID);

	return true;
}

// 다른 World의 객체를 제외하고 Component 교차 중 최근접 결과를 선택한다.
bool UWorld::SweepSingle(const FRay& WorldRay, float MaxDistance, float Radius, FHitResult& OutHit, AActor* IgnoreActor,
                         bool bBlockingOnly)
{
	OutHit = FHitResult(1.0f);
	if (MaxDistance <= 0.0f || !std::isfinite(MaxDistance) || Radius < 0.0f || !std::isfinite(Radius))
		return false;
	Scene.UpdateAllTransforms();
	float NearestT = MaxDistance;
	const FVector Extent(Radius, Radius, Radius);
	if (bBlockingOnly)
	{
		// 도형은 렌더 프록시가 없으므로 직접 검사한다. 표시 여부는 충돌 여부와 별개다.
		// 기존 메시 Sweep과 같은 확장 AABB 방식이며, 바닥/트리거는 bBlockComponent=false로 둔다.
		for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
		{
			UPrimitiveComponent* Component = *It;
			AActor* Owner = Component->GetOwner();
			if (!Component->IsRegistered() || Component->GetWorld() != this || !Component->bBlockComponent ||
			    !Owner || Owner == IgnoreActor || !Owner->GetActorEnableCollision())
				continue;
			if (!Cast<UShapeComponent>(Component) && !Component->GetMeshData())
				continue;

			const FBox Bounds = Component->CalcBounds();
			const FVector Min = Bounds.Min - Extent, Max = Bounds.Max + Extent;
			float Enter = 0.0f, Exit = NearestT;
			FVector Normal = -WorldRay.Direction;
			bool bIntersects = true;
			for (int32 Axis = 0; Axis < 3; ++Axis)
			{
				const float Origin = WorldRay.Origin[Axis], Direction = WorldRay.Direction[Axis];
				if (std::abs(Direction) <= SMALL_NUMBER)
				{
					if (Origin < Min[Axis] || Origin > Max[Axis])
					{
						bIntersects = false;
						break;
					}
					continue;
				}
				float Near = (Min[Axis] - Origin) / Direction, Far = (Max[Axis] - Origin) / Direction;
				if (Near > Far)
					std::swap(Near, Far);
				if (Near > Enter)
				{
					Enter = Near;
					Normal = FVector::ZeroVector;
					Normal[Axis] = Direction > 0.0f ? -1.0f : 1.0f;
				}
				Exit = std::min(Exit, Far);
				if (Enter > Exit)
				{
					bIntersects = false;
					break;
				}
			}
			if (!bIntersects)
				continue;
			NearestT = Enter;
			OutHit.bBlockingHit = true;
			OutHit.bStartPenetrating = Enter == 0.0f;
			OutHit.HitComponent = Component;
			OutHit.Distance = Enter;
			OutHit.Time = Enter / MaxDistance;
			OutHit.Location = WorldRay.PointAt(Enter);
			OutHit.ImpactPoint = OutHit.Location - Normal * Radius;
			OutHit.Normal = OutHit.ImpactNormal = Normal;
		}
		return OutHit.bBlockingHit;
	}
	const FPreparedRay PreparedRay(WorldRay);
	Scene.BVH.TraceClosest(
	    [&](const FBox& Bounds, float& OutEnterT)
	    {
		    return RayIntersectsAABB(PreparedRay, Bounds.Min - Extent, Bounds.Max + Extent, OutEnterT);
	    },
	    [&](FPrimitiveSceneProxy* Proxy, float& InOutNearestT)
	    {
		    UPrimitiveComponent* Component = Proxy ? Proxy->GetComponent() : nullptr;
		    if (!Component || !Component->IsShown(true) ||
		        !Component->GetOwner() || !Component->GetOwner()->GetActorEnableCollision() ||
		        Component->GetOwner() == IgnoreActor || Component->GetOwner()->GetWorld() != this)
			    return false;
		    if (!Proxy->GetMesh())
		    {
			    const FMatrix& WorldToLocal = Proxy->GetWorldToLocal();
			    const FRay LocalRay{
			        .Origin = WorldToLocal.TransformPosition(WorldRay.Origin),
			        .Direction = WorldToLocal.TransformVector(WorldRay.Direction)};
			    float T = InOutNearestT;
			    if (!Component->LineTraceComponentLocal(LocalRay, T) || T > InOutNearestT)
				    return false;
			    OutHit.bBlockingHit = true;
			    OutHit.HitComponent = Component;
			    OutHit.Distance = T;
			    OutHit.Time = T / MaxDistance;
			    OutHit.ImpactPoint = WorldRay.Origin + WorldRay.Direction * T;
			    OutHit.Location = OutHit.ImpactPoint;
			    OutHit.ImpactNormal = -WorldRay.Direction;
			    OutHit.Normal = OutHit.ImpactNormal;
			    InOutNearestT = T;
			    return true;
		    }

		    FAABB Bounds = Proxy->GetBounds();
		    Bounds.Extent += Extent;
		    float T = InOutNearestT;
		    if (!RayIntersectsAABB(WorldRay, Bounds.Center - Bounds.Extent, Bounds.Center + Bounds.Extent, T) ||
		        T > InOutNearestT)
			    return false;

		    const FVector Point = WorldRay.Origin + WorldRay.Direction * T;
		    const FVector Offset = Point - Bounds.Center;
		    const float X = Bounds.Extent.X > 0.0f ? Offset.X / Bounds.Extent.X : 0.0f;
		    const float Y = Bounds.Extent.Y > 0.0f ? Offset.Y / Bounds.Extent.Y : 0.0f;
		    const float Z = Bounds.Extent.Z > 0.0f ? Offset.Z / Bounds.Extent.Z : 0.0f;
		    const float AX = std::abs(X), AY = std::abs(Y), AZ = std::abs(Z);
		    FVector Normal = AX >= AY && AX >= AZ ? FVector(X >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
		                     : AY >= AZ           ? FVector(0.0f, Y >= 0.0f ? 1.0f : -1.0f, 0.0f)
		                                          : FVector(0.0f, 0.0f, Z >= 0.0f ? 1.0f : -1.0f);
		    if (Normal.Dot(WorldRay.Direction) > 0.0f)
			    return false;

		    OutHit.bBlockingHit = true;
		    OutHit.HitComponent = Component;
		    OutHit.Distance = T;
		    OutHit.Time = T / MaxDistance;
		    OutHit.ImpactPoint = Point;
		    OutHit.Location = Point;
		    OutHit.ImpactNormal = Normal;
		    OutHit.Normal = Normal;
		    InOutNearestT = T;
		    return true;
	    },
	    NearestT);
	return OutHit.bBlockingHit;
}

void UWorld::GatherSweepCandidates(const FBox& Bounds, const AActor* IgnoreActor, TArray<FPrimitiveSceneProxy*>& OutCandidates)
{
	OutCandidates.Reset();
	// 이번 프레임 한 번만. 파티클마다 부르지 않는다
	Scene.UpdateAllTransforms();

	Scene.BVH.Query(
	    [&Bounds](const FBox& NodeBounds)
	    {
		    return NodeBounds.Min.X <= Bounds.Max.X && NodeBounds.Max.X >= Bounds.Min.X &&
		           NodeBounds.Min.Y <= Bounds.Max.Y && NodeBounds.Max.Y >= Bounds.Min.Y &&
		           NodeBounds.Min.Z <= Bounds.Max.Z && NodeBounds.Max.Z >= Bounds.Min.Z;
	    },
	    [&](FPrimitiveSceneProxy* Proxy)
	    {
		    // SweepSingle의 메시 경로와 같은 조건. 메시가 없는 프록시(파티클, 빌보드)는 제외
		    UPrimitiveComponent* Component = Proxy ? Proxy->GetComponent() : nullptr;
		    if (!Component || !Proxy->GetMesh() || !Component->IsShown(true))
			    return;
		    const AActor* Owner = Component->GetOwner();
		    if (!Owner || Owner == IgnoreActor || !Owner->GetActorEnableCollision() || Owner->GetWorld() != this)
			    return;
		    OutCandidates.Add(Proxy);
	    });
}

bool UWorld::SweepAgainstCandidates(const TArray<FPrimitiveSceneProxy*>& Candidates, const FRay& WorldRay,
                                    float MaxDistance, float Radius, FHitResult& OutHit)
{
	OutHit = FHitResult(1.0f);
	if (Candidates.IsEmpty() || MaxDistance <= 0.0f)
		return false;

	const FVector Extent(Radius, Radius, Radius);
	float NearestT = MaxDistance;
	for (FPrimitiveSceneProxy* Proxy : Candidates)
	{
		FAABB Bounds = Proxy->GetBounds();
		Bounds.Extent += Extent;
		const FVector Min = Bounds.Center - Bounds.Extent;
		const FVector Max = Bounds.Center + Bounds.Extent;

		float T = NearestT;
		if (!RayIntersectsAABB(WorldRay, Min, Max, T) || T > NearestT)
			continue;

		// 시작점이 이미 박스 안 → 법선을 믿을 수 없으므로 호출자가 건너뛰게 표시
		const FVector& O = WorldRay.Origin;
		const bool bInside = O.X > Min.X && O.X < Max.X && O.Y > Min.Y && O.Y < Max.Y && O.Z > Min.Z && O.Z < Max.Z;

		const FVector Point = WorldRay.Origin + WorldRay.Direction * T;
		const FVector Offset = Point - Bounds.Center;
		const float X = Bounds.Extent.X > 0.0f ? Offset.X / Bounds.Extent.X : 0.0f;
		const float Y = Bounds.Extent.Y > 0.0f ? Offset.Y / Bounds.Extent.Y : 0.0f;
		const float Z = Bounds.Extent.Z > 0.0f ? Offset.Z / Bounds.Extent.Z : 0.0f;
		const float AX = std::abs(X), AY = std::abs(Y), AZ = std::abs(Z);
		const FVector Normal = AX >= AY && AX >= AZ ? FVector(X >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
		                       : AY >= AZ           ? FVector(0.0f, Y >= 0.0f ? 1.0f : -1.0f, 0.0f)
		                                            : FVector(0.0f, 0.0f, Z >= 0.0f ? 1.0f : -1.0f);
		// 면에서 멀어지는 방향이면 이미 빠져나가는 중
		if (!bInside && Normal.Dot(WorldRay.Direction) > 0.0f)
			continue;

		NearestT = T;
		OutHit.bBlockingHit = true;
		OutHit.bStartPenetrating = bInside;
		OutHit.HitComponent = Proxy->GetComponent();
		OutHit.Distance = T;
		OutHit.Time = T / MaxDistance;
		OutHit.ImpactPoint = Point;
		OutHit.Location = Point;
		OutHit.ImpactNormal = Normal;
		OutHit.Normal = Normal;
	}
	return OutHit.bBlockingHit;
}

bool UWorld::LineTraceSingle(const FRay& WorldRay, FHitResult& OutHit,
                             FBillboardTraceTransform ResolveBillboard, const void* ViewContext)
{
	SCOPE_CYCLE_COUNTER_ALWAYS(EditorStats::STAT_PickingTime_Name);
	OutHit = FHitResult();
	Scene.UpdateAllTransforms();
	float NearestT = std::numeric_limits<float>::max();

	const auto TraceComponent = [&](FPrimitiveSceneProxy* Proxy, float& InOutNearestT)
	{
		UPrimitiveComponent* Component = Proxy ? Proxy->GetComponent() : nullptr;
		if (!Component || !Component->IsShown(IsGameWorld()))
			return false;
		// A singular transform cannot provide a meaningful local ray.
		const float Determinant = Proxy->GetLocalToWorld().Determinant();
		if (!std::isfinite(Determinant) || Determinant == 0.0f)
			return false;
		if (UStaticMesh* Mesh = Proxy->GetMesh())
		{
			const FMatrix& WorldToLocal = Proxy->GetWorldToLocal();
			const FRay LocalRay{
			    .Origin = WorldToLocal.TransformPosition(WorldRay.Origin),
			    .Direction = WorldToLocal.TransformVector(WorldRay.Direction)};

			float T = InOutNearestT;
			if (!RayIntersectsMesh(LocalRay, Mesh->GetMeshData(), T))
				return false;

			OutHit.HitComponent = Proxy->GetComponent();
			OutHit.Distance = T;
			OutHit.ImpactPoint = WorldRay.Origin + WorldRay.Direction * T;
			InOutNearestT = T;
			return true;
		}

		if (UBillboardComponent* Billboard = Cast<UBillboardComponent>(Component))
		{
			if (!ResolveBillboard)
			{
				FHitResult Hit;
				if (!Billboard->LineTraceComponent(WorldRay, Hit) ||
				    Hit.Distance >= InOutNearestT)
				{
					return false;
				}

				OutHit = Hit;
				InOutNearestT = Hit.Distance;
				return true;
			}

			const FMatrix BillboardToWorld = ResolveBillboard(*Billboard, ViewContext);

			const FRay LocalRay = ToLocalRay(WorldRay, BillboardToWorld);

			float T = InOutNearestT;
			if (!Billboard->LineTraceComponentLocal(LocalRay, T))
			{
				return false;
			}

			OutHit.HitComponent = Billboard;
			OutHit.Distance = T;
			OutHit.ImpactPoint = WorldRay.Origin + WorldRay.Direction * T;
			InOutNearestT = T;
			return true;
		}

		const FMatrix& WorldToLocal = Proxy->GetWorldToLocal();
		const FRay LocalRay{
		    .Origin = WorldToLocal.TransformPosition(WorldRay.Origin),
		    .Direction = WorldToLocal.TransformVector(WorldRay.Direction)};

		float T = InOutNearestT;
		if (!Component->LineTraceComponentForPickingLocal(LocalRay, T))
		{
			return false;
		}

		OutHit.HitComponent = Component;
		OutHit.Distance = T;
		OutHit.ImpactPoint = WorldRay.Origin + WorldRay.Direction * T;
		InOutNearestT = T;
		return true;
	};

	Scene.BVH.TraceClosest(
	    [&](const FBox& Bounds, float& OutEnterT)
	    {
		    double Enter, Exit;
		    if (!RayIntersectsAABBInterval(WorldRay, Bounds.Min, Bounds.Max, NearestT, Enter, Exit))
			    return false;
		    OutEnterT = float(Enter);
		    return true;
	    },
	    [&](FPrimitiveSceneProxy* Proxy, float& OutNearestT)
	    { return TraceComponent(Proxy, OutNearestT); },
	    NearestT);

	return OutHit.HitComponent != nullptr;
}

void UWorld::SetPreviewPhysicsEnabled(bool bEnabled)
{
	if (IsGameWorld() || bPreviewPhysicsEnabled == bEnabled)
		return;
	bPreviewPhysicsEnabled = bEnabled;
	if (bEnabled && PhysicsScene)
	{
		PhysicsScene->ResetTime();
		PhysicsScene->SetGravityZ(GetGravityZ());
	}
}

void UWorld::BeginPlay()
{
	if (!IsGameWorld() || bBegunPlay)
		return;
	if (PhysicsScene)
	{
		PhysicsScene->ResetTime();
		// 레벨의 중력 설정(WorldSettings)을 물리 씬에 넣는다. 차량도 씬 중력으로 갱신한다.
		PhysicsScene->SetGravityZ(GetGravityZ());
	}

	AWorldSettings* WorldSettings = GetWorldSettings();
	UClass* GameModeClass = WorldSettings ? WorldSettings->DefaultGameMode.Get() : nullptr;
	if (!GameModeClass)
	{
		// 맵이 정하지 않았으면 프로젝트 기본 GameMode를 쓴다 (UE GameMapsSettings::GlobalDefaultGameMode).
		const FGameSettings Settings = FGameSettings::Load(FPaths::ToUtf8(FPaths::ProjectDir() / L"Config/DefaultGame.ini"));
		if (!Settings.GlobalDefaultGameMode.empty())
		{
			UClass* GlobalClass = FindClass(Settings.GlobalDefaultGameMode);
			if (GlobalClass && GlobalClass->IsChildOf(AGameModeBase::StaticClass()))
				GameModeClass = GlobalClass;
			else
				KRS_LOG(Warning, "GlobalDefaultGameMode '{}' is not a GameMode class", Settings.GlobalDefaultGameMode);
		}
	}

	// 설정이 비어 있거나 잘못된 경우에도 엔진 기본 GameMode로 시작한다.
	if (!GameModeClass)
		GameModeClass = AGameModeBase::StaticClass();

	// GameMode로 컨트롤러를 만들고, 배치된 Pawn 중 AutoPossessPlayer가 설정된 것이 있으면 우선 빙의한다.
	if (!AuthorityGameMode)
		AuthorityGameMode = Cast<AGameModeBase>(SpawnActor(GameModeClass));

	if (AuthorityGameMode)
	{
		if (!PlayerController)
			PlayerController = AuthorityGameMode->SpawnPlayerController();

		if (!PlayerPawn)
		{
			for (ULevel* Level : Levels)
			{
				if (!Level)
					continue;
				for (AActor* Actor : Level->GetActors())
				{
					if (APawn* Pawn = Cast<APawn>(Actor); Pawn && Pawn->AutoPossessPlayer == EAutoReceiveInput::Player0)
					{
						PlayerPawn = Pawn;
						break;
					}
				}
				if (PlayerPawn)
					break;
			}
		}

		if (!PlayerPawn)
		{
			// 이동할 때 받은 태그로 찾는다. 처음 시작했거나 태그가 없으면 기본 시작 지점을 쓴다.
			APlayerStart* StartSpot = AuthorityGameMode->FindPlayerStart(URL.Portal);
			PlayerPawn = AuthorityGameMode->SpawnDefaultPawnFor(StartSpot);
		}
	}
	else
	{
		KRS_LOG(Error, "Failed to spawn GameMode: {}", GameModeClass->Name);
	}

	if (PlayerController)
		PlayerController->SpawnPlayerCameraManager();

	if (PlayerController && PlayerPawn)
		PlayerController->Possess(PlayerPawn);

	// 기존 액터 목록을 고정한 후 시작한다. BeginPlay 중 생성된 액터는 대기열로 간다.
	TArray<AActor*> InitialActors;
	for (ULevel* Level : Levels)
		if (Level)
			for (AActor* Actor : Level->GetActors())
				if (Actor)
					InitialActors.Add(Actor);
	bBegunPlay = true;
	for (AActor* Actor : InitialActors)
		Actor->BeginPlay();

	// BeginPlay 중 생성된 액터도 PIE 입력 전에 시작한다.
	while (!BeginPlayList.IsEmpty())
	{
		AActor* Actor = BeginPlayList.Peek();
		BeginPlayList.Dequeue();
		if (Actor)
			Actor->BeginPlay();
	}
	// 같은 월드에서 EndPlay 후 다시 시작할 때도 바디는 새로 만든다.
	// 두 번 돈다: 관절(UPhysicsConstraintComponent)은 잇는 바디가 먼저 있어야 하므로, 첫 번에 바디가 없어
	// 만들지 못한 상태는 두 번째에 만든다. 이미 만든 상태는 CreatePhysicsState가 건너뛴다.
	for (int32 Pass = 0; Pass < 2; ++Pass)
		for (TObjectIterator<UActorComponent> Component; Component; ++Component)
			if (Component->GetWorld() == this && Component->IsRegistered())
				Component->CreatePhysicsState();
}

void UWorld::EndPlay()
{
	while (!RegisteredClothComponents.IsEmpty())
	{
		auto& Entry =
		    RegisteredClothComponents[RegisteredClothComponents.Num() - 1];
		UnregisterClothComponent(*Entry.Component);
	}

	ClothScene.reset();

	if (PhysicsScene)
		PhysicsScene->ClearBodies();
	CoroutineScheduler.Reset();
	bBegunPlay = false;
	if (PlayerController)
	{
		PlayerController->ClearInputState();
		PlayerController->UnPossess();
	}
	PlayerController = nullptr;
	PlayerPawn = nullptr;
	AuthorityGameMode = nullptr;
	bIsPaused = false;
}

void UWorld::SetPaused(bool bPaused)
{
	const bool bEnteringPause = bPaused && !bIsPaused;
	bIsPaused = bPaused;
	if (bEnteringPause && PlayerController)
		PlayerController->ClearInputState();
}

UWorld* UWorld::CreateWorld(const EWorldType InWorldType, bool bInformEngineOfWorld, FName WorldName, FPhysicsSystem* PhysicsSystem)
{
	UWorld* NewWorld = NewObject<UWorld>(nullptr, WorldName);
	if (!NewWorld)
		return nullptr;
	NewWorld->SetFlags(EObjectFlags::RF_Transactional);
	NewWorld->WorldType = InWorldType;
	if (!NewWorld->Init(PhysicsSystem))
	{
		delete NewWorld;
		return nullptr;
	}

	return NewWorld;
}

UWorld* UWorld::GetDuplicatedWorldForPIE(UWorld* InWorld)
{
	if (!InWorld)
	{
		return nullptr;
	}

	UWorld* PIEWorld = CreateWorld(EWorldType::PIE, false);
	if (!PIEWorld)
		return nullptr;

	FObjectDuplicationParameters Params(InWorld, nullptr);
	Params.DuplicationSeed.Add(InWorld, PIEWorld);
	Params.DuplicationSeed.Add(InWorld->GetPersistentLevel(), PIEWorld->GetPersistentLevel());
	Params.PortFlags = EPropertyPortFlags::PPF_DuplicateForPIE;

	StaticDuplicateObjectEx(Params);
	const UNavigationSystemV1* SourceNavigation = InWorld->GetNavigationSystem();
	UNavigationSystemV1* PIENavigation = PIEWorld->GetNavigationSystem();
	if (SourceNavigation && PIENavigation && !PIENavigation->CopyBuiltDataFrom(*SourceNavigation))
	{
		KRS_LOG(Warning, "[NavMesh] Could not load the editor navigation data in PIE.");
	}
	return PIEWorld;
}

void UWorld::PostDuplicate(bool bDuplicateForPIE)
{
	Super::PostDuplicate(bDuplicateForPIE);
	if (PhysicsScene)
		PhysicsScene->ResetTime();

	if (!bDuplicateForPIE)
	{
		assert(PersistentLevel);

		// Update the persistent level's owning world. This is needed for some initialization
		if (!PersistentLevel->OwningWorld)
		{
			PersistentLevel->OwningWorld = this;
		}
	}

	for (AActor* Actor : PersistentLevel->GetActors())
	{
		if (!Actor)
			continue;

		for (UActorComponent* Component : Actor->GetComponents())
			if (USceneComponent* SceneComp = Cast<USceneComponent>(Component))
				SceneComp->MarkTransformDirty();

		Actor->RegisterAllComponents();
	}

	Scene.BuildBVH();
}

void UWorld::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record); // "Properties"

	FArchive& Ar = Record.GetUnderlyingArchive();
	PersistentLevel->Serialize(Record.EnterRecord("PersistentLevel"));
}

float UWorld::GetEffectiveTimeDilation() const
{
	const float HitStop = (HitStopTimeRemaining > 0.0f) ? HitStopDilation : 1.0f;
	return FMath::Clamp(GlobalTimeDilation * HitStop, MinTimeDilation, MaxTimeDilation);
}

void UWorld::StartHitStop(float Duration, float Dilation)
{
	// 진행 중인 히트스탑이 있으면 더 강한(느린) 쪽을 유지한다.
	// 약하고 짧은 히트스탑이 들어와 진행 중인 강한 히트스탑을 덮어쓰지 않게 한다.
	if (HitStopTimeRemaining > 0.0f)
	{
		HitStopDilation = std::min(HitStopDilation, Dilation);
	}
	else
	{
		HitStopDilation = Dilation;
	}
	HitStopTimeRemaining = std::max(HitStopTimeRemaining, Duration);
}

void UWorld::TickCloth(float DeltaTime)
{
	const bool bCanSimulate =
	    WorldType == EWorldType::EditorPreview
	        ? bPreviewClothEnabled
	        : bBegunPlay;

	if (!bCanSimulate || !ClothScene ||
	    RegisteredClothComponents.IsEmpty() ||
	    !std::isfinite(DeltaTime) || DeltaTime <= 0.0f)
	{
		return;
	}

	// 1. 모든 인스턴스의 입력 준비
	TArray<FVector> SkinnedPositions;

	for (auto& Entry : RegisteredClothComponents)
	{
		auto& Component = *Entry.Component;
		const auto* Mesh = Component.GetSkeletalMesh();

		if (Component.GetComponentSpaceTransform().IsEmpty())
			Component.UpdateBoneTransformsDeferred();

		const FVector Location = Component.GetWorldLocation();
		const FQuat Rotation = Component.GetWorldRotation().Quaternion();
		const FMatrix ClothToWorld = FTransform(Rotation.Normalized(), Location).GetLocalMatrix();

		for (auto& Section : Entry.Sections)
		{
			const auto* Data = Mesh
			                       ? Mesh->FindClothingLOD(0, Section.SectionIndex)
			                       : nullptr;

			if (!RefreshClothSectionInstance(Component, Section, Data))
				continue;

			ClothScene->UpdateVirtualParticles(Section.InstanceId, *Data);

			const float ConfiguredThickness = Section.Config.CollisionThickness;
			const float CollisionThickness =
			    std::isfinite(ConfiguredThickness) && ConfiguredThickness > 0.0f
			        ? ConfiguredThickness
			        : 0.0f;

			Section.bInputsReady =
			    Component.BuildClothPose(*Data, SkinnedPositions) &&
			    BuildClothCollisionFrame(
			        Section.CollisionBinding, Component.GetComponentSpaceTransform(),
					CollisionThickness,
			        Section.CollisionFrame);

			if (Section.bInputsReady && PhysicsScene && Component.CollidesWithEnvironment())
			{
				AppendClothEnvironmentCollision(
				    *PhysicsScene, Component, SkinnedPositions, Data->MaxDistances,
				    Section.bNeedsReset ? nullptr : &Section.LastWorldParticleBounds,
				    CollisionThickness,
				    Section.CollisionFrame);
			}

			if (Section.bInputsReady)
			{
				Section.bInputsReady = ClothScene->UpdateClothInputs(
				    Section.InstanceId, *Data, SkinnedPositions,
				    Location, Rotation,
				    Section.Config.GravityZ,
				    Section.CollisionFrame,
				    Section.bNeedsReset);
			}

			if (!ClothScene->SetClothActive(
			        Section.InstanceId, Section.bInputsReady))
			{
				Section.bInputsReady = false;
			}

			if (Section.bInputsReady)
			{
				Section.CollisionToWorld = ClothToWorld;
				PhysicsStats::GCounters.ClothEnvironmentShapesSkipped.Current +=
				    Section.CollisionFrame.NumEnvironmentShapesSkippedByBudget;
			}
			else
				Section.bNeedsReset = true;
		}
	}

	// 2. 월드 Solver 한번 실행
	const bool bStepped = ClothScene->Tick(DeltaTime);

	// 3. 섹션 결과를 모아 컴포넌트마다 한 번 제출
	for (auto& Entry : RegisteredClothComponents)
	{
		TArray<FClothSectionPositions> Results;

		for (auto& Section : Entry.Sections)
		{
			FClothSectionPositions Result;
			Result.SectionIndex = Section.SectionIndex;

			const bool bRead =
			    bStepped && Section.bInputsReady &&
			    ClothScene->ReadClothPositions(
			        Section.InstanceId, Result.Positions);

			Section.bNeedsReset = !bRead;
			if (bRead && !Result.Positions.IsEmpty())
			{
				const FVector First = Result.Positions[0];
				FBox LocalBounds{First, First};
				for (const FVector& P : Result.Positions)
					LocalBounds.Expand(FBox{P, P});

				Section.LastWorldParticleBounds =
				    LocalBounds.GetWorldAABB(Section.CollisionToWorld);

				Results.Add(std::move(Result));
			}
		}

		Entry.Component->SetClothPositions(Results);
	}
}
