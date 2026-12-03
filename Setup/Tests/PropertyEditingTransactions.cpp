#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/PropertyHandle.h"
#include "Engine/Level.h"
// Test fixture only: bind the headless world without initializing a renderer.
#define private public
#include "Editor/KurisuEd/EditorEngine.h"
#undef private
#include <cstdio>
#include <cstdlib>

static void Check(bool Value, const char* Message)
{
    if (!Value) { std::fprintf(stderr, "FAIL: %s\n", Message); std::exit(1); }
    std::printf("PASS: %s\n", Message);
}

int main()
{
    UWorld* World = NewObject<UWorld>();
    World->SetPersistentLevel(NewObject<ULevel>(World));
    World->SetCurrentLevel(World->GetPersistentLevel());
    AActor* A = World->SpawnActor<AActor>(FName("PropertyTestA"));
    AActor* B = World->SpawnActor<AActor>(FName("PropertyTestB"));
    auto* CA = A->GetRootComponent();
    auto* CB = B->GetRootComponent();
    auto* Editor = NewObject<UEditorEngine>();
    Editor->EditorWorld = World;
    auto& History = Editor->GetUndoHistory();
    FPropertyEditSession Session;
    Session.Configure(World, &History);
    FScopedPropertyEditSession Active(Session);
    TArray<UObject*> Objects;
    Objects.Add(CA); Objects.Add(CB);
    const FProperty* Transform = CA->GetClass()->FindPropertyByName("Transform");
    Check(Transform != nullptr, "reflected transform available");
    TArray<void*> Values;
    Values.Add(Transform->ContainerPtrToValuePtr(CA));
    Values.Add(Transform->ContainerPtrToValuePtr(CB));
    FPropertyHandle Handle(*Transform, Objects, Values);
    Check(!Session.HasPendingChanges() && !History.CanUndo(), "idle creates no snapshot");
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 30; });
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 60; });
    Session.Commit();
    Check(History.CanUndo(), "handle writes create undo");
    Check(CA->GetWorldLocation().X == 60 && CB->GetWorldLocation().X == 60,
        "handle notifications refresh world transforms");
    History.Undo(*Editor);
    Check(CA->GetRelativeLocation().X == 0 && CB->GetRelativeLocation().X == 0 && !History.CanUndo(),
        "one undo restores both objects and intermediate edits");
    History.Redo(*Editor);
    Check(CA->GetRelativeLocation().X == 60 && CB->GetRelativeLocation().X == 60, "redo restores both objects");
    History.Clear();
    Handle.SetValue([](void*) {});
    Session.Commit();
    Check(!History.CanUndo(), "no-op produces no undo entry");
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 80; });
    Session.Reset();
    Check(!Session.HasPendingChanges() && !History.CanUndo(), "world reset discards pending edit");
    {
        FEditorUndoHistory::FScopedSuppress Suppress(History);
        Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 90; });
    }
    Session.Commit();
    Check(!History.CanUndo(), "suppressed recording creates no entry");
    {
        FScopedPropertyTargets Targets(Objects);
        FScopedPropertyEdit Change;
        CA->SetRelativeLocation(FVector(100,0,0));
        CB->SetRelativeLocation(FVector(110,0,0));
    }
    Session.Commit();
    History.Undo(*Editor);
    Check(CA->GetRelativeLocation().X == 90 && CB->GetRelativeLocation().X == 90,
        "customization setters use the same undo path");
    History.Clear();
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 120; });
    Session.DiscardActor(A);
    Session.Commit();
    History.Undo(*Editor);
    Check(CA->GetRelativeLocation().X == 120 && CB->GetRelativeLocation().X == 90,
        "discarding an actor preserves other pending targets");
    History.Clear();
    ImGui::CreateContext();
    ImGui::SetActiveID(101, nullptr);
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 140; });
    Session.EndFrame();
    Check(Session.HasPendingChanges() && !History.CanUndo(), "active drag remains a pending transaction");
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 160; });
    ImGui::ClearActiveID();
    Session.EndFrame();
    History.Undo(*Editor);
    Check(CA->GetRelativeLocation().X == 120 && CB->GetRelativeLocation().X == 90 && !History.CanUndo(),
        "drag release commits exactly one undo step");
    History.Clear();
    ImGui::SetActiveID(201, nullptr);
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 180; });
    ImGui::SetActiveID(202, nullptr);
    Handle.SetValue([](void* P) { static_cast<FTransform*>(P)->Location.X = 200; });
    ImGui::ClearActiveID();
    Session.EndFrame();
    History.Undo(*Editor);
    Check(CA->GetRelativeLocation().X == 180 && CB->GetRelativeLocation().X == 180 && History.CanUndo(),
        "different widgets create separate undo steps");
    History.Undo(*Editor);
    Check(CA->GetRelativeLocation().X == 120 && CB->GetRelativeLocation().X == 90,
        "earlier widget edit keeps its own original values");
    History.Clear();
    FFloatProperty ReadOnly;
    ReadOnly.PropertyFlags = CPF_EditConst;
    float Locked = 7;
    TArray<UObject*> SingleObject; SingleObject.Add(CA);
    TArray<void*> SingleValue; SingleValue.Add(&Locked);
    FPropertyHandle LockedHandle(ReadOnly, SingleObject, SingleValue);
    Check(LockedHandle.SetValue([](void* P) { *static_cast<float*>(P) = 9; }) == FPropertyAccess::Fail
        && Locked == 7 && !Session.HasPendingChanges(), "read-only handle rejects writes before recording");
    ImGui::DestroyContext();
    Editor->EditorWorld = nullptr;
    std::puts("All property transaction checks passed.");
}
