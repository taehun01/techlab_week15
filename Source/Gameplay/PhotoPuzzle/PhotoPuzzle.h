#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Physics/BodyInstance.h"
#include "Math/Frustum.h"
#include "Render/Material.h"
#include "Render/StaticMeshData.h"
#include "UI/Image.h"
#include "UObject/WeakObjectPtr.h"

#include <memory>
#include <optional>

#include "PhotoPuzzle.generated.h"

class APhotoPickupActor;
class APerspectivePhotoActor;
class UBoxComponent;
struct FBodyInstance;
class UCameraComponent;
class UCameraModifier_Photo;
class UInteractableComponent;
class UFont;
class UPrimitiveComponent;
class UMaterial;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UTextBlock;
class UTexture2D;
class UUserWidget;
class UPauseMenuWidget;
class APhotoPuzzlePlatform;
class APortalActor;
struct FLuaScriptInstance;
struct FPhotoFrame;
struct FPreCapturedPhoto;
struct FSceneView;
struct FMeshCutSolid;

enum class EHeldObjectState : uint8
{
	None,
	Item,
	Photo
};

enum class ECapturedActorKind : uint8
{
	StaticMesh,
	Battery,
	PowerPad,
	TV,
	Portal,
	PhotoPickup
};

struct FPhotoCapturedActor
{
	ECapturedActorKind Kind = ECapturedActorKind::StaticMesh;
	FTransform ActorInPhoto;
	FString MeshPath;
	TArray<UMaterial*> Materials;
	bool bUseTriangleMeshCollision = false;
	FName CollisionProfile = FName("BlockAll");
	bool bPhotoCaptureTarget = true;
	bool bUseModernTV = false;
	bool bRequiresPower = true;
	FString SourcePowerTargetName;
	TArray<FString> PoweredTargetNames;
	int32 RequiredBatteryCount = 1;
	float BatteryDetectionRadius = 72.0f;
	float BatteryDetectionHeight = 85.0f;
	bool bGrayscaleBattery = false;
	FName DestinationCameraName;
	FString NextMapPath;
	int32 RequiredPowerSources = 1;
	bool bGrayscaleFrame = false;
	bool bShowLockScreen = false;
	FString PickupPhotoTitle;
	FString PickupPhotoAssetPath;
	TSharedPtr<const FPreCapturedPhoto> PickupPhoto;
};

struct FHeldPhotoSlot
{
	FString Title;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FPhotoCapturedActor> CapturedActors;
	FFrustumPlanes Volume{};
	FMatrix PhotoToClip;
	FStaticMeshData BackdropMesh;
	TSharedPtr<UTexture2D> Texture;
	TSharedPtr<UTexture2D> BackdropTexture;
	FString PhotoAssetPath; // .kphoto 에셋에서 온 사진이면 그 경로
	std::optional<float> RequiredPlacementRoll;
	float Aspect = 1.5f;
	FVector2 ThumbnailSize = FVector2(300.0f, 188.0f);
};

struct FRewindInteractableState
{
	TWeakObjectPtr<AActor> Actor;
	FVector Location;
	FRotator Rotation;
	bool bHeld = false;
	bool bPickedUp = false;
};

struct FRewindSample
{
	float Time = 0.0f;
	FVector Location;
	FRotator ControlRotation;
	FVector EyeLocation = FVector(0.0f, 0.0f, 65.0f);
	bool bGrounded = false;
	TArray<FRewindInteractableState> Interactables;
};

enum class EPhotoRewindMode : uint8
{
	None,
	Hold,
	FallRecovery,
	Quick,
};

enum class EPhotoRewindAction : uint8
{
	None,
	Capture,
	Placement,
};

struct FRewindPhotoEvent
{
	float Time = 0.0f;
	uint64 Sequence = 0;
	EPhotoRewindAction Action = EPhotoRewindAction::None;
	TUniquePtr<FRewindSample> BeforeAction;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<APortalActor>> CutPortals;
	TWeakObjectPtr<APhotoPickupActor> PickedUpPhoto; // 월드에서 주운 사진 액터. 되감기 때 제자리에 되살린다
	TWeakObjectPtr<APerspectivePhotoActor> MaterializedPerspective; // 원근 정렬로 실체화된 퍼즐 액터. 되감기 때 조각으로 복원한다
	TWeakObjectPtr<AActor> RewindGimmickActor; // 복사기·고정카메라·인스턴트카메라 픽업 되감기용
	int32 RewindGimmickCounter = -1;
	TArray<FHeldPhotoSlot> InventorySnapshot;
	int32 ActivePhotoIndexSnapshot = -1;
	int32 RemainingFilmSnapshot = -1;
	bool bInstantCameraUnlockedSnapshot = true;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FPhotoCapturedActor> CapturedActors;
	FFrustumPlanes Volume{};
	FMatrix PhotoToClip;
	FStaticMeshData BackdropMesh;
	TSharedPtr<UTexture2D> Texture;
	FString PhotoAssetPath;
	TSharedPtr<UTexture2D> BackdropTexture;
	FVector2 ImageSize = FVector2(300.0f, 188.0f);
	FString Status;
	bool bHasPhoto = false;
	bool bHeld = false;
	bool bUsed = false;
	bool bAiming = false;
	float AimBlend = 0.0f;
	float RollAngle = 0.0f;
};

UCLASS()
class UPhotoRewindTimeline : public UWidget
{
	GENERATED_BODY()

public:
	UPhotoRewindTimeline();
	void Begin(float OldestTime, float StartTime, const TArray<FRewindPhotoEvent>& Events,
		EPhotoRewindMode Mode, float TargetTime, uint64 TargetSequence);
	void SetTime(float Time) { CurrentTime = Time; }
	void ClearTarget();
	void Finish();
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;

private:
	struct FMarker
	{
		float Time;
		uint64 Sequence;
		EPhotoRewindAction Action;
	};

	TArray<FMarker> Markers;
	UFont* Font = nullptr;
	float OldestTime = 0.0f;
	float StartTime = 0.0f;
	float CurrentTime = 0.0f;
	float TargetTime = 0.0f;
	uint64 TargetSequence = 0;
	bool bHasTarget = false;
	double FadeStartedAt = -1.0;
};

UCLASS()
class UPhotoPuzzleFrame : public UWidget
{
	GENERATED_BODY()

public:
	UPhotoPuzzleFrame();
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	void TriggerShutter();
	void UpdateShutter(float DeltaTime);
	bool IsShutterPlaying() const;
	float FilmAspect;
	bool bShowCaptureFrame = true;
	bool bShowCrosshair = true;
	bool bInteractFocused = false;

private:
	float ShutterElapsed = -1.0f;
};

UCLASS()
class UPhotoPuzzleImage : public UImage
{
	GENERATED_BODY()

public:
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	void SetMeshOverlay(const TArray<FPhotoPuzzlePiece>& Pieces, const FMatrix& PhotoToClip);
	void ToggleMeshOverlay() { bShowMeshOverlay = !bShowMeshOverlay; }
	void SetThumbnailSize(const FVector2& InSize) { ThumbnailSize = InSize; }
	FVector2 GetThumbnailSize() const { return ThumbnailSize; }
	void SetPlacementVisual(float InAimAlpha, float InRotationDeg, float InHoldProgress)
	{
		AimAlpha = InAimAlpha;
		RotationDeg = InRotationDeg;
		HoldProgress = InHoldProgress;
	}

private:
	struct FOverlayTriangle
	{
		FVector2 Points[3];
		bool bCut;
	};
	TArray<FOverlayTriangle> OverlayTriangles;
	FVector2 ThumbnailSize = FVector2(300.0f, 188.0f);
	float AimAlpha = 0.0f;
	float RotationDeg = 0.0f;
	float HoldProgress = 0.0f;
	bool bShowMeshOverlay = false;
};

// 화면 아래 반투명 검은 띠에 "화자: 대사"를 왼쪽 정렬 흰 굵은 글씨로 그린다
UCLASS()
class UPhotoSubtitleBar : public UWidget
{
	GENERATED_BODY()

public:
	UPhotoSubtitleBar();
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	void SetLine(const FString& InText) { Text = InText; }

private:
	UFont* Font = nullptr;
	FString Text;
};

enum class EKeyHintIcon : uint8
{
	Key,
	MouseLeft,
	MouseRight,
	MouseWheel,
};

struct FKeyHintCap
{
	EKeyHintIcon Icon = EKeyHintIcon::Key;
	FString Label;
};

// 튜토리얼 조작 도움말: 키캡·마우스 아이콘을 나란히 놓고 오른쪽에 한글 설명을 붙인다
UCLASS()
class UPhotoKeyHint : public UWidget
{
	GENERATED_BODY()

public:
	UPhotoKeyHint();
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	void SetHint(const TArray<FKeyHintCap>& InCaps, const FString& InText)
	{
		Caps = InCaps;
		Text = InText;
	}
	float FadeAlpha = 0.0f;

private:
	UFont* Font = nullptr;
	TArray<FKeyHintCap> Caps;
	FString Text;
};

UCLASS()
class APhotoPuzzleCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	APhotoPuzzleCharacter();
	void BeginPlay() override;
	void Tick(float DeltaTime) override;
	void AddControllerPitchInput(float Value) override {}
	UCameraComponent* GetEyeCamera() const { return EyeCamera; }

private:
	UCameraComponent* EyeCamera = nullptr;
	FVector StartLocation;
};

UCLASS()
class APhotoPuzzlePlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	APhotoPuzzlePlayerController();
	~APhotoPuzzlePlayerController() override;
	void BeginPlay() override;
	void EndPlay() override;
	void Tick(float DeltaTime) override;
	void InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition) override;
	void InputAxis(EGameInputAxis Axis, float Delta) override;
	void ResetFrameInput() override;
	void ClearInputState() override;
	bool IsRewinding() const { return RewindMode != EPhotoRewindMode::None; }
	EPhotoRewindMode GetRewindMode() const { return RewindMode; }
	float GetRewindVisualStrength() const;
	void GetRewindVisualParams(float& OutStrength, float& OutTimeSeconds, float& OutBandPhase) override;
	bool StartAutoRewind();
	void SetRewindEnabled(bool bInEnabled);
	EHeldObjectState GetHeldState() const { return HeldState; }
	AActor* GetHeldActor() const { return HeldActor.Get(); }

private:
	// ESC 일시 정지 메뉴를 열고 닫는다. 여는 동안 월드를 멈추고 커서를 보인다.
	void SetPauseMenuOpen(bool bOpen);
	void OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame);
	void FinishPhotoCapture();
	void CreateHeldPhotoCard();
	void UpdateHeldPhotoVisual(UTexture2D* Texture, float Aspect);
	void UpdateHeldPhotoTransform(APhotoPuzzleCharacter& Character);
	void UpdateInteractionFocus(APhotoPuzzleCharacter& Character);
	void ClearInteractionFocus();
	void TryPickUp(APhotoPuzzleCharacter& Character, AActor& Target, UInteractableComponent& Interactable);
	void UpdateHeldItem(APhotoPuzzleCharacter& Character, float DeltaTime);
	void DropHeldItem(APhotoPuzzleCharacter& Character);
	void SetPhotoHeld(bool bInHeld);
	void AddPhotoToInventory(FHeldPhotoSlot Slot, bool bSelectAndHold = true);
	void SyncActivePhotoFromInventory();
	void CycleHeldPhoto();
	void ApplyStageSettings();
	void StartSubtitleSequence(const FString& Speaker, const TArray<FString>& Lines);
	void ShowCurrentSubtitle();
	void TickSubtitles(float DeltaTime);
	void TickSubtitleTriggers(const APhotoPuzzleCharacter& Character);
	void FireSubtitleEvent(const FString& EventName);
	void TickKeyHints(float DeltaTime);
	void MarkKeyHintLearned(int32 Hint);
	void TryRunVerifyScreenshots();
	void ApplyLoadedPhotoAsset(const FPhotoAssetData& Asset, const FString& AssetPath);
	void RebuildPreviews();
	void UpdatePlacement(APhotoPuzzleCharacter& Character);
	bool IsPhotoPlacementRollAligned() const;
	void PlacePhoto();
	bool FindCutTargets(TArray<APhotoPuzzlePlatform*>& OutTargets, FString* OutFailedAsset = nullptr,
		FString* OutFailureReason = nullptr) const;
	bool FindCutTargetsForVolume(const FFrustumPlanes& Volume, const APerspectivePhotoActor* ExcludedOwner,
		TArray<APhotoPuzzlePlatform*>& OutTargets, FString* OutFailedAsset = nullptr,
		FString* OutFailureReason = nullptr) const;
	void UpdatePerspectivePuzzles(APhotoPuzzleCharacter& Character, float DeltaTime);
	void MaterializePerspectivePhoto(APerspectivePhotoActor& Puzzle);
	void ClearPreviews();

	struct FPendingCapture;
	TUniquePtr<FPendingCapture> PendingCapture;
	TUniquePtr<FLuaScriptInstance> PhotoPolicy;
	FFrustumPlanes VolumeInPhoto{};
	FMatrix PhotoToClip;
	FStaticMeshData PhotoBackdropMesh;
	FFrustumPlanes PlacementVolume{};
	FTransform PlacementAnchor;
	TArray<TUniquePtr<UStaticMesh>> PreviewMeshes;
	void RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime);
	void ConfigureRewindBridge(const FString& PartPrefix, const FString& TriggerPlank);
	void TickRewindBridge(const APhotoPuzzleCharacter& Character);
	void ApplyRewindBridgePose(float Time);
	void DiscardPhotoEvents(int32 Count);
	void CaptureInteractables(TArray<FRewindInteractableState>& OutStates) const;
	void SetAllInteractablesRewindSuspended(bool bSuspended);
	void PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned,
		TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets = {},
		APhotoPickupActor* PickedUpPhoto = nullptr,
		APerspectivePhotoActor* MaterializedPerspective = nullptr,
		TUniquePtr<FRewindSample> BeforeAction = {}, EPhotoRewindAction Action = EPhotoRewindAction::None,
		TArray<TWeakObjectPtr<APortalActor>> CutPortals = {},
		AActor* GimmickActor = nullptr, int32 GimmickPrevCounter = -1);
	FRewindSample CaptureRewindSample(APhotoPuzzleCharacter& Character, float Time) const;
	TUniquePtr<FRewindSample> CaptureRewindMarker(const char* Action, APhotoPuzzleCharacter* Character) const;
	void ApplyRewindSample(APhotoPuzzleCharacter& Character, const FRewindSample& A, const FRewindSample& B, float Alpha);
	bool StartRewind(EPhotoRewindMode Mode, float TargetTime, uint64 TargetSequence = 0);
	bool StartQuickRewind();
	void UpdateRewindInput();
	void ResetRewindInput();
	void TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime);
	void StopRewind(const FRewindSample* ExactSample = nullptr);
	void ApplyPhotoEvent(const FRewindPhotoEvent& Event, bool bExact = false);

	TWeakObjectPtr<UCameraModifier_Photo> PhotoModifier;
	TWeakObjectPtr<AActor> HeldActor;
	TWeakObjectPtr<UInteractableComponent> FocusedInteractable;
	TWeakObjectPtr<APerspectivePhotoActor> AligningPerspective;
	TArray<FPhotoPuzzlePiece> PhotoPieces;
	TArray<FPhotoCapturedActor> PhotoCapturedActors;
	TArray<FHeldPhotoSlot> PhotoInventory;
	int32 ActivePhotoIndex = -1;
	TArray<UStaticMeshComponent*> PlacementPreviews;
	TArray<FRewindSample> RewindSamples;
	TArray<FRewindPhotoEvent> RewindEvents;
	USceneComponent* HeldPhotoRoot = nullptr;
	UStaticMeshComponent* HeldPhotoFrameMesh = nullptr;
	UStaticMeshComponent* HeldPhotoPictureMesh = nullptr;
	UMaterial* HeldPhotoPictureMaterial = nullptr;
	UMaterial* ValidPreviewMaterial = nullptr;
	UMaterial* BlockedPreviewMaterial = nullptr;
	UUserWidget* PhotoHUD = nullptr;
	UPauseMenuWidget* PauseMenu = nullptr;
	UPhotoPuzzleFrame* PhotoFrame = nullptr;
	UPhotoPuzzleImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	UPhotoSubtitleBar* SubtitleBar = nullptr;
	UPhotoKeyHint* KeyHint = nullptr;
	UPhotoRewindTimeline* RewindTimeline = nullptr;
	FString StageTitle;
	struct FSubtitleSequence
	{
		FString Speaker;
		TArray<FString> Lines;
	};
	// 앞 대사가 끝나기 전에 들어온 대사는 끊지 않고 뒤에 잇는다
	TArray<FSubtitleSequence> SubtitleQueue;
	int32 SubtitleIndex = -1;
	float SubtitleTimer = 0.0f;
	float TeleportArrivalDelay = -1.0f;
	int32 ActiveKeyHint = -1;
	float KeyHintElapsed = 0.0f;
	float StageElapsed = 0.0f;
	bool bInstantCameraUnlocked = true;
	int32 RemainingFilm = -1;
	EMaterialRenderStyle ActiveCameraFilter = EMaterialRenderStyle::Default;
	int32 VerifyShotFrameDelay = 0;
	bool bVerifyShotsDone = false;
	TSharedPtr<UTexture2D> CapturedTexture;
	TSharedPtr<UTexture2D> BackdropTexture;
	FString CurrentPhotoAssetPath;
	FString CaptureStatus;
	FString PlacementStatus;
	EHeldObjectState HeldState = EHeldObjectState::None;
	float HeldPhotoAspect = 300.0f / 188.0f;
	float RecordTime = 0.0f;
	float SampleAccum = 0.0f;
	float LastGroundedTime = 0.0f;
	float RewindTime = 0.0f;
	float RewindTargetTime = 0.0f;
	float RewindHoldTime = 0.0f;
	float RewindFadeStrength = 0.0f;
	struct FRewindBridgePart
	{
		TWeakObjectPtr<UBoxComponent> Box;
		FVector Location;
		FRotator Rotation;
		ECollisionEnabled Collision;
	};
	TArray<FRewindBridgePart> RewindBridgeParts;
	TWeakObjectPtr<UBoxComponent> RewindBridgeTrigger;
	FVector RewindBridgeCenter;
	float RewindBridgeCollapseTime = -1.0f;
	double RewindFadeStartedAt = 0.0;
	float RewindBandPhase = 0.0f;
	double LastRewindVisualTime = -1.0;
	double RewindPressedAt = -1.0;
	double FirstRewindTapAt = -1.0;
	double QuickRewindStartedAt = 0.0;
	float QuickRewindStartTime = 0.0f;
	float QuickRewindDuration = 0.0f;
	uint64 NextRewindEventSequence = 1;
	uint64 QuickRewindTargetSequence = 0;
	enum class EPhotoHoldState : uint8
	{
		None,
		Ready,
		Aiming,
	};
	bool IsPhotoHeld() const { return HoldState != EPhotoHoldState::None; }
	bool IsPhotoAiming() const { return HoldState == EPhotoHoldState::Aiming; }

	EPhotoHoldState HoldState = EPhotoHoldState::None;
	float AimBlendAlpha = 0.0f;
	float PhotoRollAngle = 0.0f;
	float PlaceHoldTime = 0.0f;
	float PerspectiveInputCooldown = 0.0f;
	bool bPerspectiveLookInputThisFrame = false;
	bool bPlaceHolding = false;
	bool bCapturePending = false;
	bool bPhotoPreviewDirty = false;
	bool bHasPhoto = false;
	bool bPhotoUsed = false;
	bool bCanPlace = false;
	bool bSnapHeldItem = false;

	UPROPERTY(EditAnywhere)
	float CaptureMaxDepth = 2000.0f;
	// Aiming 상태에서 좌클릭을 길게 눌러 배치하기까지 필요한 시간(초)
	UPROPERTY(EditAnywhere)
	float PlaceHoldDuration = 0.45f;
	// Aiming 상태에서 마우스 휠 한 칸당 사진 회전 각도(도)
	UPROPERTY(EditAnywhere)
	float PhotoRotateStepDeg = 15.0f;
	bool bRewindEnabled = true;
	EPhotoRewindMode RewindMode = EPhotoRewindMode::None;
	bool bHasGroundedSample = false;

	// 찍은 사진 앵커의 pitch·yaw·roll을 이 각도(도) 단위로 끊는다. 0이면 보는 각도 그대로 놓는다 (기본).
	// 끊으면 경계 근처에서 같은 시점이어도 한 단계 어긋나고, 눈을 중심으로 회전해 먼 조각이 크게 튄다
	UPROPERTY(EditAnywhere)
	float PlacementAngleSnap = 0.0f;

	TWeakObjectPtr<class ASeatChairActor> SeatedChair;
	FVector PreSitLocation = FVector::ZeroVector;
	FRotator PreSitRotation = FRotator(0.0f, 0.0f, 0.0f);
	void StandUpFromChair();
};

UCLASS()
class APhotoPuzzleGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	APhotoPuzzleGameMode();
};

UCLASS()
class APhotoPuzzlePlatform : public AActor
{
	GENERATED_BODY()

public:
	APhotoPuzzlePlatform();
	~APhotoPuzzlePlatform() override;
	void BeginPlay() override;
	void EndPlay() override;
	UBoxComponent& GetBox() { return *Box; }
	const UBoxComponent& GetBox() const { return *Box; }
	const UStaticMeshComponent& GetMesh() const;
	UStaticMeshComponent* StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform,
		const FBodyInstance* Settings, const FMeshCutSolid* MovableSolid);
	void CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
		std::shared_ptr<const FMeshCutSolid> Solid, bool bCut, bool bUseBoxPhysics);
	void UndoPhotoCut();
	void DiscardOldestPhotoCut();
	bool IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume, bool* OutSolidInitFailed = nullptr,
		FString* OutFailureReason = nullptr) const;
	bool HasDebugPhotoCut() const { return DebugSourceMesh != nullptr; }
	const FMeshCutSolid* GetPhotoCutSolid() const { return PhotoCutSolid.get(); }
	bool IsPlacedPhotoPiece() const { return bPlacedPhotoPiece; }
	void SetPhotoPieceCaptureMetadata(const FPhotoPuzzlePiece& Piece)
	{
		bPlacedPhotoPiece = true;
		bPhotoCaptureTarget = Piece.bPhotoCaptureTarget;
	}
	bool IsSimulatingPhysics() const;

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = false;

private:
	UPROPERTY(EditAnywhere)
	FVector DebugCutHalfExtent = FVector(0, 0, 0);

	UPROPERTY(EditAnywhere)
	bool bDebugShowCavity = false;

	UStaticMesh* DebugSourceMesh = nullptr;
	FBodyInstance DebugSourceBoxSettings;
	bool bDebugBoxUsedDefaultCollision = false;
	EComponentMobility DebugSourceMeshMobility = EComponentMobility::Movable;
	TUniquePtr<UMaterial> DebugShellMaterial;
	TUniquePtr<UMaterial> DebugCutMaterial;
	TUniquePtr<UStaticMesh> DebugResultMesh;

	struct FPhotoCutState
	{
		std::shared_ptr<const FMeshCutSolid> PreviousSolid;
		TUniquePtr<UStaticMesh> PreviousMesh;
		UStaticMeshComponent* PreviousComponent = nullptr;
		FBodyInstance SourceCollision;
		FBodyInstance BoxCollision;
		bool bSourceUsedDefaultCollision = false;
		bool bBoxUsedDefaultCollision = false;
		bool bSourceVisible = false;
	};
	TArray<TUniquePtr<FPhotoCutState>> PhotoCutHistory;
	std::shared_ptr<const FMeshCutSolid> PhotoCutSolid;
	TUniquePtr<UStaticMesh> PhotoResultMesh;
	UStaticMeshComponent* PhotoResultComponent = nullptr;
	bool bPlacedPhotoPiece = false;

	UBoxComponent* Box = nullptr;
	UStaticMeshComponent* Mesh = nullptr;
};

UCLASS()
class APhotoPuzzleBackdrop : public AActor
{
	GENERATED_BODY()

public:
	APhotoPuzzleBackdrop();
	~APhotoPuzzleBackdrop() override;
	void EndPlay() override;
	bool InitializeBackdrop(const FStaticMeshData& MeshData, TSharedPtr<UTexture2D> InTexture);

private:
	UStaticMeshComponent* Mesh = nullptr;
	TSharedPtr<UTexture2D> BackdropTexture;
	TUniquePtr<UStaticMesh> BackdropMesh;
	UMaterial* BackdropMaterial = nullptr;
};

UCLASS()
class APhotoPuzzleExit : public AActor
{
	GENERATED_BODY()

public:
	APhotoPuzzleExit();
	void PostConstruct() override;
	void BeginPlay() override;
	void EndPlay() override;
	void Tick(float DeltaTime) override;
	void TriggerExit();
	void SetPowerSourceState(const FString& SourceName, bool bPowered);
	bool IsPowered() const;

	UPROPERTY(EditAnywhere)
	bool bUseTeleporterMesh = true;

	// true면 텔레포터를 조준하고 [E]로 순간이동해야 클리어된다 (false면 오버랩으로도 클리어)
	UPROPERTY(EditAnywhere)
	bool bRequireInteractToExit = false;

	UPROPERTY(EditAnywhere)
	FString ClearMessage = "Exit reached";

	// 비어 있지 않으면 텔레포터 연출 종료 후 해당 씬 파일로 자동 전환한다
	UPROPERTY(EditAnywhere)
	FString NextMapPath;

	UPROPERTY(EditAnywhere)
	bool bRequiresPower = false;

	UPROPERTY(EditAnywhere)
	int32 RequiredPowerSources = 1;

	UPROPERTY(EditAnywhere)
	float TransitionDuration = 1.25f;

private:
	void ApplyTeleporterVisuals();
	void RefreshPowerVisual();
	void HandleBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent);

	UStaticMeshComponent* TeleporterMesh = nullptr;
	UStaticMeshComponent* TeleporterMatMesh = nullptr;
	UStaticMeshComponent* TeleporterBoxMesh = nullptr;
	UStaticMeshComponent* LeftPost = nullptr;
	UStaticMeshComponent* RightPost = nullptr;
	UStaticMeshComponent* Lintel = nullptr;
	UInteractableComponent* Interactable = nullptr;
	UMaterial* TeleporterScreenMat = nullptr;
	TArray<FString> ActivePowerSources;
	bool bReached = false;
	bool bTransitioning = false;
	float TransitionElapsed = 0.0f;
	FVector TransitionStartLoc;
	FRotator TransitionStartRot;
	FVector TransitionGoalLoc;
	FRotator TransitionGoalRot;
};
