# Scene Migration Guide: `APhotoPuzzlePlatform` -> `AStaticMeshActor` + `UPhotoCuttableComponent`

이 저장소는 사진 절삭/촬영 구조가 `APhotoPuzzlePlatform` + Lua 정책(`PhotoPuzzlePolicy`)에서 `AStaticMeshActor` + `UPhotoCuttableComponent` 구조로 전환되었습니다.
이전 코드 기반으로 작업 중이던 `.scene` 파일을 최신 브랜치(`#83` 이후)로 가져올 때는 아래 자동 스크립트 또는 수동/충돌 해결 규칙을 따르세요.

---

## 1. 권장 방법: 자동 마이그레이션 및 검증 스크립트 실행

작업 중인 `.scene` 파일(들)에 대해 리포지토리 루트에서 아래 명령을 실행합니다.

```powershell
# 1) 특정 씬 파일만 마이그레이션 (단일 파일 또는 디렉터리 지정 가능, --dry-run 지원)
node Setup/Tools/MigratePhotoPuzzlePlatforms.mjs MyProject/Content/Scenes/<YourScene>.scene

# 2) 마이그레이션 정합성 검증 (이전 커밋과 1:1 비교하려면 --baseline-ref <기존_커밋_또는_브랜치> 지정)
node Setup/Tests/VerifyPhotoPuzzleSceneMigration.mjs --scene MyProject/Content/Scenes/<YourScene>.scene --baseline-ref <기존_커밋_해시>

# git 베이스라인 없이 구조/규칙만 검증할 경우:
node Setup/Tests/VerifyPhotoPuzzleSceneMigration.mjs --scene MyProject/Content/Scenes/<YourScene>.scene --no-baseline
```

> 참고: Git 머지/리베이스 충돌이 발생한 경우, 먼저 팀원 브랜치 버전의 `.scene`을 기준으로 충돌을 수용한 뒤 위 스크립트를 실행하면 안전하게 최신 스키마로 변환됩니다.

---

## 2. 수동 마이그레이션 / Git 충돌 해결 규칙 (에이전트 지시용)

스크립트를 쓰지 않거나 개별 액터를 수동 수정·검토해야 할 때는 **모든 `APhotoPuzzlePlatform` 액터에 대해 아래 규칙을 정확히 적용**하고, 기존의 일반 `AStaticMeshActor` 및 기믹 액터는 수정하지 마세요.

### A. 액터 헤더 & 프로퍼티
1. `"Class"`: `"APhotoPuzzlePlatform"` -> `"AStaticMeshActor"`
2. `"RootComponentName"` 키가 있으면 `"UStaticMeshComponent"`로 변경
3. `actor.Properties`에서 다음 3개 필드를 제거하고 `UPhotoCuttableComponent.Properties`로 이동:
   - `bPhotoCaptureTarget` -> `bCanBeCaptured` (`actor.Name === "PhotoSourcePlatform"`인 경우도 `true`)
   - `DebugCutHalfExtent` -> `DebugCutHalfExtent`
   - `bDebugShowCavity` -> `bDebugShowCavity`
4. `actor.Name`, `ScriptPath`, `bActorEnableCollision` 등 나머지 액터 프로퍼티는 그대로 유지 (`RewindBridge` 대상 이름 `Bridge_South_*` 등 절대 변경 금지).
5. 씬 내 다른 액터가 `ParentActor === <이 액터>` 이면서 `ParentComponent`가 `"PlatformBox"` 또는 `"PlatformMesh"`인 경우 `"UStaticMeshComponent"`로 변경.

### B. 컴포넌트 병합 (`PlatformBox` + `PlatformMesh` -> 단일 `UStaticMeshComponent`)
1. `UBoxComponent`(`PlatformBox`)와 `UStaticMeshComponent`(`PlatformMesh`)를 하나의 루트 `UStaticMeshComponent`로 합칩니다:
   - `"Class": "UStaticMeshComponent"`
   - `"Name": "UStaticMeshComponent"`
   - `"DefaultSubobjectName": "UStaticMeshComponent"`
   - `"Parent": ""`
   - `PlatformMesh.OverrideMaterials`가 있으면 그대로 유지 (머티리얼 슬롯 누락 주의)
2. **월드 트랜스폼 합성** (`USceneComponent::GetWorldMatrix()` 기준):
   - `PlatformMesh.Properties.Transform`이 없거나 항등 변환(`Loc=(0,0,0), Rot=(0,0,0), Scale=(1,1,1)`)이면 `PlatformBox.Properties.Transform`을 그대로 사용.
   - 항등 변환이 아니면 부모(`PlatformBox`)와 자식(`PlatformMesh`)을 합성해 기록:
     - `Location`: `PlatformBox.WorldMatrix.TransformPosition(PlatformMesh.Location)`
     - `Rotation`: `(PlatformBox.Quat * PlatformMesh.Quat).ToFRotator()`
     - `Scale`: `PlatformBox.Scale * PlatformMesh.Scale`
3. **`APhotoPuzzlePlatform` 생성자 기본값 명시 보존 (중요!)**:
   `UStaticMeshComponent`의 C++ 기본값(`Mobility = Movable`, `bGenerateOverlapEvents = true`, `CollisionProfileName = Custom`)과 달라서 생략하면 동작이 깨집니다. 반드시 아래 값을 명시하세요:
   - `Mobility`: `PlatformBox.Properties.Mobility` 값 유지, 생략되어 있었다면 **`"Static"`** 명시
   - `BodyInstance`: `PlatformBox.Properties.BodyInstance` 유지 (`CollisionProfileName`이 비어 있으면 `"BlockAll"` 보충). `BodyInstance` 자체가 생략되어 있었다면 **`{ "CollisionProfileName": "BlockAll" }`** 명시
   - `bGenerateOverlapEvents`: `PlatformBox.Properties.bGenerateOverlapEvents` 유지, 생략되어 있었다면 **`false`** 명시
   - `StaticMesh`: `PlatformMesh.Properties.StaticMesh` 유지 (생략 시 엔진 기본값 `"Cube"`)
   - `bVisible` / `bHiddenInGame`: `PlatformBox` 또는 `PlatformMesh` 어느 한쪽이라도 `bVisible: false`(예: 투명 충돌체 `*_TrunkCol`) 또는 `bHiddenInGame: true`였으면 반드시 보존
   - `bUseDefaultCollision`, `bBlockComponent`, `bCastShadow`, `bReceiveShadow`, `bCanEverAffectNavigation`, `bUseTriangleMeshCollision`, `bReceivesDecals`, `bAutoActivate`: 기존 값 유지
   - `UBoxComponent` 전용 키(`BoxExtent`, `ShapeColor`, `bDrawOnlyIfSelected`)는 **제거**

### C. `UPhotoCuttableComponent` 추가 & 부가 컴포넌트 유지
1. `UPhotoProtectionComponent` 등 액터에 붙어 있던 다른 컴포넌트는 그대로 유지합니다 (단, `Parent`가 `"PlatformBox"` 또는 `"PlatformMesh"`였으면 `"UStaticMeshComponent"`로 변경).
2. 다음 컴포넌트를 `actor.Components`에 추가합니다:
```json
{
  "Class": "UPhotoCuttableComponent",
  "Name": "PhotoCuttable",
  "DefaultSubobjectName": "",
  "Parent": "",
  "Properties": {
    "bCanBeCut": true,
    "bCanBeCaptured": false,
    "CutMode": "Auto"
  }
}
```
   - `bCanBeCaptured`: 기존 `actor.Properties.bPhotoCaptureTarget === true` 또는 `actor.Name === "PhotoSourcePlatform"`이면 `true`, 아니면 `false`
   - 기존 `DebugCutHalfExtent`, `bDebugShowCavity`가 있었으면 `PhotoCuttable.Properties`에 포함

---

## 3. 일반 `AStaticMeshActor`를 새로 절삭/촬영 대상으로 만들고 싶다면 (선택)
- 구버전처럼 `APhotoPuzzlePlatform`으로 새로 배치할 필요가 없습니다.
- 일반 `AStaticMeshActor`에 `UPhotoCuttableComponent`만 추가하고 `bCanBeCut` / `bCanBeCaptured` / `CutMode`(`Auto` | `SolidOnly` | `SurfaceOnly`)를 설정하면 됩니다.
- 기존 `APhotoPuzzlePlatform`이 아닌 일반 `AStaticMeshActor`·기믹 액터는 자동 마이그레이션 대상에서 제외되므로 그대로 유지하세요.
