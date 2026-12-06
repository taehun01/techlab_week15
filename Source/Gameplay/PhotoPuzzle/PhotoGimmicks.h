#pragma once

#include "GameFramework/Actor.h"
#include "Render/Material.h"
#include "PhotoGimmicks.generated.h"

class UBoxComponent;
class UInteractableComponent;
class UStaticMeshComponent;

const char* GetPhotoFilterLabel(EMaterialRenderStyle Style);

// 스테이지별 뷰파인더 규칙 설정 (카메라 해금 여부, 필름 수, 기본 필터, 스테이지 제목)
UCLASS()
class APhotoStageSettingsActor : public AActor
{
	GENERATED_BODY()

public:
	APhotoStageSettingsActor();

	UPROPERTY(EditAnywhere)
	FString StageTitle = "Viewfinder";

	// false면 인스턴트 카메라를 주워야 [F] 카메라 모드를 사용할 수 있다.
	UPROPERTY(EditAnywhere)
	bool bStartWithInstantCamera = true;

	// -1이면 무제한, 0 이상이면 유한 필름 카운터
	UPROPERTY(EditAnywhere)
	int32 InitialFilmCount = -1;

	UPROPERTY(EditAnywhere)
	FString InitialFilterName = "Default";

	// 같은 접두사의 발판과 받침을 한 다리로 묶고, 지정한 판자에서 첫 붕괴를 시작한다.
	UPROPERTY(EditAnywhere)
	FString RewindBridgePartPrefix;

	UPROPERTY(EditAnywhere)
	FString RewindBridgeTriggerPlank;

	// 0 초과면 플레이어 인스턴트 카메라의 촬영 최대 깊이(CaptureMaxDepth)를 이 값으로 설정한다.
	UPROPERTY(EditAnywhere)
	float PlayerCaptureMaxDepth = 0.0f;

	EMaterialRenderStyle GetInitialFilter() const
	{
		if (InitialFilterName == "Grayscale") return EMaterialRenderStyle::Grayscale;
		if (InitialFilterName == "Painterly") return EMaterialRenderStyle::Painterly;
		if (InitialFilterName == "Sketch")    return EMaterialRenderStyle::Sketch;
		if (InitialFilterName == "PixelArt")  return EMaterialRenderStyle::PixelArt;
		return EMaterialRenderStyle::Default;
	}
};

// 복사기 액터 (03570.jpg) — 들고 있는 사진을 RemainingCopies 횟수만큼 복제한다
UCLASS()
class APhotoCopierActor : public AActor
{
	GENERATED_BODY()

public:
	APhotoCopierActor();
	void BeginPlay() override;

	UPROPERTY(EditAnywhere)
	int32 MaxCopies = 3;

	int32 GetRemainingCopies() const { return RemainingCopies; }
	bool CanCopy() const { return RemainingCopies > 0; }
	void ConsumeCopy();
	void SetRemainingCopies(int32 NewCount);

private:
	void RefreshPrompt();

	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* BodyMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
	int32 RemainingCopies = 3;
};

// 전원 패드 액터 (s01710.jpg, 06210.jpg, 10290.jpg)
//   설정한 수만큼 배터리(원본·사진 복제본)가 올라가면 연결된 텔레포터·전원 문·TV에 전원을 공급한다
UCLASS()
class APhotoPowerPad : public AActor
{
	GENERATED_BODY()

public:
	APhotoPowerPad();
	void BeginPlay() override;
	void EndPlay() override;
	void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere)
	TArray<FString> PoweredTargetNames;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 1))
	int32 RequiredBatteryCount = 1;

	UPROPERTY(EditAnywhere)
	float DetectionRadius = 72.0f;

	UPROPERTY(EditAnywhere)
	float DetectionHeight = 85.0f;

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = true;

	bool IsPowered() const { return bIsPowered; }

	static FVector GetCollisionHalfExtent() { return FVector(62.0f, 62.0f, 4.0f); }

private:
	void ApplyPowerState(bool bNewPowered);
	void NotifyTargets(bool bNewPowered);

	UBoxComponent* PadBox = nullptr;
	UStaticMeshComponent* BaseMesh = nullptr;
	UStaticMeshComponent* RimMesh = nullptr;
	UMaterial* RimMaterial = nullptr;
	TArray<UStaticMeshComponent*> ChargeIndicators;
	UMaterial* InactiveIndicatorMaterial = nullptr;
	UMaterial* ActiveIndicatorMaterial = nullptr;
	int32 DetectedBatteryCount = 0;
	bool bIsPowered = false;
};

// 전원 연동 개폐 문 (09630.jpg)
UCLASS()
class APhotoPowerDoor : public AActor
{
	GENERATED_BODY()

public:
	APhotoPowerDoor();
	void BeginPlay() override;
	void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere)
	FVector OpenOffset = FVector(0.0f, 0.0f, -310.0f);

	UPROPERTY(EditAnywhere)
	int32 RequiredPowerSources = 1;

	UPROPERTY(EditAnywhere)
	float OpenSpeed = 2.2f;

	void SetPowerSourceState(const FString& SourceName, bool bPowered);
	bool IsOpen() const { return bIsOpen; }

private:
	void RefreshState();

	UBoxComponent* DoorBox = nullptr;
	UStaticMeshComponent* DoorMesh = nullptr;
	UStaticMeshComponent* IndicatorMesh = nullptr;
	UMaterial* IndicatorMaterial = nullptr;
	TArray<FString> ActivePowerSources;
	FVector ClosedLocation;
	float OpenAlpha = 0.0f;
	bool bLocationCached = false;
	bool bIsOpen = false;
};

// 전원 연동 및 사진 복제 가능 TV (04830.jpg, 08670.jpg)
UCLASS()
class APhotoTVActor : public AActor
{
	GENERATED_BODY()

public:
	APhotoTVActor();
	void BeginPlay() override;

	UPROPERTY(EditAnywhere)
	bool bUseModernTV = false;

	UPROPERTY(EditAnywhere)
	bool bRequiresPower = true;

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = true;

	void SetPowerSourceState(const FString& SourceName, bool bPowered);
	bool IsPoweredOn() const { return !bRequiresPower || !ActivePowerSources.IsEmpty(); }

	static FVector GetCollisionHalfExtent() { return FVector(32.0f, 44.0f, 36.0f); }

private:
	void RefreshVisual();

	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* TVMesh = nullptr;
	UStaticMeshComponent* ScreenMesh = nullptr;
	UMaterial* ScreenMaterial = nullptr;
	TArray<FString> ActivePowerSources;
};

// 고정 카메라 스탠드 (05610.jpg) — 제자리 시점에서 RemainingShots 회 촬영해 사진 지급
UCLASS()
class AFixedCameraStandActor : public AActor
{
	GENERATED_BODY()

public:
	AFixedCameraStandActor();
	void BeginPlay() override;
	void RegisterAllComponents() override;
	void PostEditChangeProperty(const FProperty& Property) override;

	UPROPERTY(EditAnywhere)
	int32 MaxShots = 3;

	UPROPERTY(EditAnywhere)
	float CaptureFOV = 60.0f;

	UPROPERTY(EditAnywhere)
	float CaptureMaxDepth = 1800.0f;

	UPROPERTY(EditAnywhere)
	FVector LensLocalOffset = FVector(28.0f, 0.0f, 150.0f);

	UPROPERTY(EditAnywhere)
	FRotator LensLocalRotation = FRotator(0.0f, 0.0f, 0.0f);

	int32 GetRemainingShots() const { return RemainingShots; }
	bool CanShoot() const { return RemainingShots > 0; }
	void ConsumeShot();
	void SetRemainingShots(int32 NewCount);
	void GetCaptureView(FVector& OutLocation, FRotator& OutRotation) const;

private:
	void RefreshPrompt();
	void RefreshShotDisplay(int32 ShotCount);

	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* ShotDisplaySegments[2][7] = {};
	UInteractableComponent* Interactable = nullptr;
	int32 RemainingShots = 3;
};

// 인스턴트 카메라 픽업 액터 (07350.jpg)
UCLASS()
class AInstantCameraPickupActor : public AActor
{
	GENERATED_BODY()

public:
	AInstantCameraPickupActor();
	void BeginPlay() override;

	// -1이면 무제한 필름, 양수면 지급할 필름 장수
	UPROPERTY(EditAnywhere)
	int32 GrantFilmCount = 6;

	void SetPickedUp(bool bInPickedUp);
	bool IsPickedUp() const { return bPickedUp; }

private:
	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* CameraMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
	bool bPickedUp = false;
};

// 필터 선택기 액터 (07470.jpg) — [E]로 카메라 필터 순환 전환
UCLASS()
class AFilterMachineActor : public AActor
{
	GENERATED_BODY()

public:
	AFilterMachineActor();
	void BeginPlay() override;

	void SetDisplayedFilter(EMaterialRenderStyle Style);

private:
	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* ConsoleMesh = nullptr;
	UStaticMeshComponent* LensMesh = nullptr;
	UMaterial* LensMaterial = nullptr;
	UInteractableComponent* Interactable = nullptr;
};

// 축음기 스토리 재생 액터 (00150.jpg, s00510.jpg)
UCLASS()
class AGramophoneActor : public AActor
{
	GENERATED_BODY()

public:
	AGramophoneActor();
	void BeginPlay() override;

	UPROPERTY(EditAnywhere)
	FString SpeakerName = "Aharon";

	UPROPERTY(EditAnywhere)
	TArray<FString> DialogueLines;

	FString GetFormattedSubtitle(int32 LineIndex) const;
	int32 GetNumLines() const { return DialogueLines.Num(); }

private:
	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* GramoMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
};

// 자막 트리거. 화자·대사는 .scene에서 고친다
//   EventName이 비어 있으면 플레이어가 박스 안에 들어올 때 한 번 나온다
//   EventName이 있으면 그 이벤트가 일어날 때 한 번 나온다 (박스 위치는 상관없음)
//     PhotoPlaced       사진을 놓아 길을 만들었을 때 (원근 사진을 맞췄을 때 포함)
//     TeleporterArrived 텔레포터를 타고 이 스테이지에 도착했을 때
//   같은 이벤트의 트리거가 여럿이면 씬에 적힌 순서대로 하나씩 쓴다
UCLASS()
class ASubtitleTriggerActor : public AActor
{
	GENERATED_BODY()

public:
	ASubtitleTriggerActor();
	bool ContainsPoint(const FVector& Point) const;

	UPROPERTY(EditAnywhere)
	FString SpeakerName;

	UPROPERTY(EditAnywhere)
	TArray<FString> DialogueLines;

	UPROPERTY(EditAnywhere)
	FString EventName;

	bool bFired = false;

private:
	UBoxComponent* TriggerBox = nullptr;
};

// 앉아서 경치를 볼 수 있는 의자/데크체어 액터 (a_006, a_024, b_001~b_014)
UCLASS()
class ASeatChairActor : public AActor
{
	GENERATED_BODY()

public:
	ASeatChairActor();
	void PostConstruct() override;
	void BeginPlay() override;

	FVector GetSeatedPawnLocation() const;
	FRotator GetSeatedViewRotation() const;

	UPROPERTY(EditAnywhere)
	FString MeshPath = "Models/Stage1Props/Prop_DeckChair_Static.fbx.bin";

	UPROPERTY(EditAnywhere)
	FVector MeshScale = FVector(1.05f, 1.05f, 1.05f);

	UPROPERTY(EditAnywhere)
	FVector SeatLocalOffset = FVector(8.0f, 0.0f, 32.0f);

	UPROPERTY(EditAnywhere)
	float SeatLookYawOffset = 0.0f;

	UPROPERTY(EditAnywhere)
	FString SpeakerName;

	UPROPERTY(EditAnywhere)
	TArray<FString> SitDialogueLines;

	bool bSitDialoguePlayed = false;

private:
	void RefreshMesh();

	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* ChairMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
};

// 메모·라디오 등 [E]로 살펴보거나 대사를 재생하는 상호작용 프롭 (a_018, a_072~a_090)
UCLASS()
class AInspectablePropActor : public AActor
{
	GENERATED_BODY()

public:
	AInspectablePropActor();
	void PostConstruct() override;
	void BeginPlay() override;

	UPROPERTY(EditAnywhere)
	FString MeshPath;

	UPROPERTY(EditAnywhere)
	FVector MeshScale = FVector(1.0f, 1.0f, 1.0f);

	UPROPERTY(EditAnywhere)
	FString ActionLabel = "살펴보기";

	UPROPERTY(EditAnywhere)
	FString DisplayName = "메모";

	UPROPERTY(EditAnywhere)
	FString SpeakerName;

	UPROPERTY(EditAnywhere)
	TArray<FString> DialogueLines;

	UPROPERTY(EditAnywhere)
	bool bPlayRadioStatic = false;

private:
	void RefreshMesh();

	UBoxComponent* RootBox = nullptr;
	UStaticMeshComponent* PropMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
};
