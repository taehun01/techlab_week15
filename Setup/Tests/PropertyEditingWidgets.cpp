#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/PropertyHandle.h"
#include <cstdio>
#include <cstdlib>

static void Check(bool Condition, const char* Message)
{
    if (!Condition) { std::fprintf(stderr, "FAIL: %s\n", Message); std::exit(1); }
    std::printf("PASS: %s\n", Message);
}
static ImVec2 ClickPosition;
static bool Frame(const std::function<bool()>& Draw, bool AxisButton = false)
{
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0,0));
    ImGui::SetNextWindowSize(ImVec2(900,700));
    ImGui::Begin("Selection regression", nullptr, ImGuiWindowFlags_NoSavedSettings);
    DetailsPrivate::BeginPropertyGridTable("Properties");
    bool Changed = Draw();
    const auto Rect = GImGui->LastItemData.Rect;
    ClickPosition = AxisButton
        ? ImVec2(ImGui::GetCurrentTable()->Columns[1].WorkMinX + 8, Rect.Min.y + 8)
        : ImVec2(Rect.Min.x + 6, Rect.Min.y + 6);
    DetailsPrivate::EndPropertyGridTable();
    ImGui::End();
    ImGui::Render();
    return Changed;
}
static bool Click(const std::function<bool()>& Draw, bool AxisButton = false)
{
    Frame(Draw, AxisButton);
    Frame(Draw, AxisButton);
    ImGuiIO& IO = ImGui::GetIO();
    const ImVec2 At = ClickPosition;
    IO.AddMousePosEvent(At.x, At.y);
    Frame(Draw, AxisButton);
    IO.AddMouseButtonEvent(0, true);
    bool Changed = Frame(Draw, AxisButton);
    IO.AddMouseButtonEvent(0, false);
    return Frame(Draw, AxisButton) || Changed;
}
int main()
{
    UObject* A = NewObject<UObject>();
    UObject* B = NewObject<UObject>();
    TArray<UObject*> Objects; Objects.Add(A); Objects.Add(B);
    TArray<void*> Values;
    FFloatProperty FloatProperty;
    float X = 1, Y = 2, Read = 0;
    Values.Add(&X); Values.Add(&Y);
    FPropertyHandle Handle(FloatProperty, Objects, Values);
    const auto GetFloat=[](void* P) { return *static_cast<float*>(P); };
    const auto Equal=[](float L, float R) { return L == R; };
    Check(Handle.GetValue(Read, GetFloat, Equal) == FPropertyAccess::MultipleValues && Read == 1, "mixed values");
    Handle.SetValue([](void* P) { *static_cast<float*>(P) = 5; });
    Check(X == 5 && Y == 5 && Handle.GetValue(Read,GetFloat,Equal) == FPropertyAccess::Success, "write all targets");
    TArray<void*> InvalidValues; InvalidValues.Add(&X);
    FPropertyHandle Invalid(FloatProperty,Objects,InvalidValues);
    Invalid.SetValue([](void* P) { *static_cast<float*>(P) = 99; });
    Check(Invalid.GetValue(Read,GetFloat,Equal) == FPropertyAccess::Fail && X == 5, "mismatched target lists fail without writes");
    InvalidValues.Add(nullptr);
    Check(!Invalid.IsValid(), "null target rejected");

    ImGui::CreateContext();
    ImGuiIO& IO = ImGui::GetIO();
    IO.IniFilename = nullptr;
    IO.DisplaySize = ImVec2(1000,800);
    IO.DeltaTime = 1.0f/60;
    IO.Fonts->AddFontDefault();
    unsigned char* Pixels; int W,H;
    IO.Fonts->GetTexDataAsRGBA32(&Pixels,&W,&H);
    bool FlagA = false, FlagB = true;
    FBoolProperty BoolProperty; BoolProperty.Name = "Enabled";
    Values.Empty(); Values.Add(&FlagA); Values.Add(&FlagB);
    auto DrawBool=[&]() { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(1);
        return DetailsPrivate::DrawMultiPropertyValue(Objects,Values,BoolProperty,"##Enabled",nullptr); };
    Check(!Frame(DrawBool) && !FlagA && FlagB, "drawing mixed bool does not write");
    Check(Click(DrawBool) && FlagA && FlagB, "mixed bool click enables every target");
    Check(Click(DrawBool) && !FlagA && !FlagB, "uniform bool click disables every target");

    FVector VA(3,80,9), VB(7,90,11);
    FVectorProperty VectorProperty; VectorProperty.Name = "Vector";
    VectorProperty.Meta.ClampMin = -10; VectorProperty.Meta.ClampMax = 10;
    Values.Empty(); Values.Add(&VA); Values.Add(&VB);
    auto DrawVector=[&]() { return DetailsPrivate::DrawMultiPropertyValue(Objects,Values,VectorProperty,"##Vector",nullptr); };
    Check(!Frame(DrawVector) && VA.X == 3 && VB.X == 7, "drawing mixed vectors does not write");
    Check(Click(DrawVector,true) && VA.X == 0 && VB.X == 0
        && VA.Y == 80 && VB.Y == 90 && VA.Z == 9 && VB.Z == 11, "reset X preserves each target Y/Z including values outside clamp");
    VA = FVector(4,80,9);
    auto DrawSingle=[&]() { return DetailsPrivate::DrawPropertyValue(A,VectorProperty,&VA,"##Vector",nullptr); };
    Check(Click(DrawSingle,true) && VA.X == 0 && VA.Y == 80 && VA.Z == 9, "single selection uses same axis editor");

    FTransform TA, TB;
    TA.Scale = FVector(2,3,4); TB.Scale = FVector(5,6,7);
    TA.Location = FVector(8,9,10); TB.Location = FVector(11,12,13);
    FTransformProperty TransformProperty; TransformProperty.Name = "Transform";
    Values.Empty(); Values.Add(&TA); Values.Add(&TB);
    auto DrawTransform=[&]() { return DetailsPrivate::DrawMultiPropertyValue(Objects,Values,TransformProperty,"##Transform",nullptr); };
    Check(Click(DrawTransform,true) && TA.Scale.X == 1 && TB.Scale.X == 1 &&
        TA.Scale.Y == 3 && TB.Scale.Y == 6 && TA.Location.X == 8 && TB.Location.X == 11,
        "transform scale reset preserves other axes and locations");

    FName NameA("First"), NameB("Second");
    FNameProperty NameProperty; NameProperty.Name = "Name";
    Values.Empty(); Values.Add(&NameA); Values.Add(&NameB);
    auto DrawName=[&]() { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(1);
        return DetailsPrivate::DrawMultiPropertyValue(Objects,Values,NameProperty,"##Name",nullptr); };
    Click(DrawName);
    IO.AddInputCharactersUTF8("Shared");
    Frame(DrawName);
    Check(NameA == FName("First") && NameB == FName("Second"), "mixed name input waits for confirmation");
    IO.AddKeyEvent(ImGuiKey_Enter,true);
    bool NameChanged = Frame(DrawName);
    IO.AddKeyEvent(ImGuiKey_Enter,false);
    Frame(DrawName);
    Check(NameChanged && NameA == FName("Shared") && NameB == FName("Shared"), "mixed names apply to every target on Enter");
    Check(!Frame([&]() { return DetailsPrivate::DrawProperties(A,nullptr); }), "common object traversal reports no idle edits");
    ImGui::DestroyContext();
    std::puts("All selection property regression checks passed.");
    return 0;
}
