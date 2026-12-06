#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/DetailCustomization.h"
#include "Editor/Details/PropertyEditSession.h"

// 컴포넌트 클래스별 추가 섹션 (UE의 IDetailCustomization에 해당). 등록은 파일 끝에서 한다.
namespace DetailsPrivate
{
	// Lua 파일을 고르는 대화상자. bCreate면 새 파일 이름을 받는다. 프로젝트 Scripts 폴더에서 시작한다.
	bool PickScriptFile(bool bCreate, const FString& DefaultName, fs::path& OutFile)
	{
		wchar_t Buffer[MAX_PATH] = {};
		wcsncpy_s(Buffer, FPaths::FromUtf8(DefaultName).c_str(), _TRUNCATE);

		std::error_code Ec;
		const fs::path ScriptsDir = fs::absolute(FPaths::ProjectScriptsDir(), Ec);
		fs::create_directories(ScriptsDir, Ec);
		const std::wstring InitialDir = ScriptsDir.wstring();

		OPENFILENAMEW Dialog = {};
		Dialog.lStructSize = sizeof(Dialog);
		Dialog.hwndOwner = GetActiveWindow();
		Dialog.lpstrFile = Buffer;
		Dialog.nMaxFile = static_cast<DWORD>(std::size(Buffer));
		Dialog.lpstrFilter = L"Lua Script (*.lua)\0*.lua\0";
		Dialog.lpstrDefExt = L"lua";
		Dialog.lpstrInitialDir = InitialDir.c_str();
		Dialog.lpstrTitle = bCreate ? L"New Lua Script" : L"Select Lua Script";
		Dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (bCreate ? 0 : OFN_FILEMUSTEXIST);

		if (!(bCreate ? GetSaveFileNameW(&Dialog) : GetOpenFileNameW(&Dialog)))
			return false;

		OutFile = Buffer;
		return true;
	}

	// 대화상자로 스크립트를 고르고 씬에 저장할 프로젝트 상대 경로를 돌려준다. 취소하거나 실패하면 빈 문자열.
	// bCreate에서 이미 있는 파일을 고르면 덮어쓰지 않고 그 파일을 연결한다.
	FString PickScriptPath(bool bCreate, AActor* Actor)
	{
		FString DefaultName;
		if (bCreate)
		{
			const FString& ScenePath = FEditorFileUtils::CurrentScenePath;
			if (!ScenePath.empty())
				DefaultName = FLuaScriptManager::FromPath(FLuaScriptManager::ToPath(ScenePath).stem()) + "_";
			DefaultName += Actor->GetName() + ".lua";
		}

		fs::path File;
		if (!PickScriptFile(bCreate, DefaultName, File))
			return {};

		const FString Key = FLuaScriptManager::MakeScriptKey(File);
		if (bCreate && !FLuaScriptManager::Get().CreateScriptFromTemplate(Key))
			return {};

		if (FPaths::FromUtf8(Key).is_absolute())
			KRS_LOG(Warning, "[Lua] {} is outside the project. It is saved as an absolute path and will not be packaged.", Key);
		return Key;
	}

	// 선택한 ScriptComponent의 스크립트 경로 입력과 파일 연결 버튼.
	void DrawScriptSlot(UScriptComponent* Script, ImFont* CustomFont)
	{
		const FString Path = Script->GetScriptPath();
		const bool bHasPath = !Path.empty();

		// 입력 중에는 버퍼를 유지하고, Enter나 포커스 이동으로 확정할 때만 경로를 바꾼다.
		// 글자마다 반영하면 치는 도중의 경로가 정규화되고 플레이 중에는 스크립트가 매번 다시 시작된다.
		static char Buffer[512] = {};
		static const UScriptComponent* BufferOwner = nullptr;
		static FString BufferSource;
		if (BufferOwner != Script || BufferSource != Path)
		{
			strncpy_s(Buffer, Path.c_str(), _TRUNCATE);
			BufferOwner = Script;
			BufferSource = Path;
		}

		if (BeginPropertyGridTable("ScriptProperties"))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel("Script Path");

			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-1.0f);
			if (CustomFont)
				ImGui::PushFont(CustomFont);
			ImGui::InputTextWithHint("##ScriptPath", "Content/Scripts/MyScript.lua", Buffer, sizeof(Buffer));
			const bool bCommitted = ImGui::IsItemDeactivatedAfterEdit();
			if (CustomFont)
				ImGui::PopFont();
			if (bCommitted)
			{
				FScopedPropertyEdit Change;
				Script->SetScriptPath(Buffer);
				BufferOwner = nullptr; // 정규화된 경로로 다시 채운다
				EndPropertyGridTable();
				return;
			}

			// 콘텐츠 드로어에서 .lua 파일을 끌어다 놓으면 그 스크립트로 바꾼다
			if (ImGui::BeginDragDropTarget())
			{
				// EndDragDropTarget이 전달된 페이로드를 비우므로 그 전에 경로를 복사해 둔다
				FString DroppedPath;
				if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::LuaScript))
				{
					DroppedPath = static_cast<const char*>(Payload->Data);
				}
				ImGui::EndDragDropTarget();
				if (!DroppedPath.empty())
				{
					FScopedPropertyEdit Change;
					Script->SetScriptPath(DroppedPath);
					BufferOwner = nullptr;
					EndPropertyGridTable();
					return;
				}
			}

			std::error_code Ec;
			if (bHasPath && !fs::exists(FLuaScriptManager::ToPath(Path), Ec))
			{
				ImGui::TextColored(EditorColor::ToVec4(EditorColor::Error), "File not found");
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel("Actions");

			ImGui::TableSetColumnIndex(1);
			// 기존 파일 연결
			if (ImGui::Button("Browse"))
			{
				FScopedPropertyEdit Change;
				const FString Picked = PickScriptPath(false, Script->GetOwner());
				if (!Picked.empty())
				{
					FScopedPropertyEdit Change;
					Script->SetScriptPath(Picked);
				}
			}
			ImGui::SameLine();
			// 템플릿에서 새 파일을 만들어 연결
			if (ImGui::Button("New"))
			{
				FScopedPropertyEdit Change;
				const FString Picked = PickScriptPath(true, Script->GetOwner());
				if (!Picked.empty())
				{
					FScopedPropertyEdit Change;
					Script->SetScriptPath(Picked);
				}
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(!bHasPath);
			if (ImGui::Button("Edit"))
			{
				FScopedPropertyEdit Change;
				FLuaScriptManager::Get().OpenScriptInEditor(Path);
			}
			ImGui::SameLine();
			// 연결만 끊는다. 파일은 남는다.
			if (ImGui::Button("Clear"))
			{
				FScopedPropertyEdit Change;
				Script->SetScriptPath({});
			}
			ImGui::EndDisabled();

			EndPropertyGridTable();
		}
	}

	void DrawSkeletalMeshSlot(USkinnedMeshComponent* Component)
	{
		TArray<USkinnedMeshComponent*> Components;
		Components.Add(Component);
		DrawMultiSkeletalMeshSlot(Components);
	}

	void DrawAnimBlueprintSlot(USkeletalMeshComponent* Component)
	{
		static std::vector<FString> Paths;
		static FString ScanMessage;
		const FString& CurrentPath = Component->GetAnimBlueprintPath();
		const FString Name = CurrentPath.empty() ? "None" : GetAssetDisplayName(CurrentPath);
		ImGui::SetNextItemWidth(-1.0f);

		if (ImGui::BeginCombo("##AnimBlueprintAsset", Name.c_str()))
		{
			if (ImGui::IsWindowAppearing())
			{
				Paths.clear();
				ScanMessage.clear();
				std::error_code Error;
				std::filesystem::recursive_directory_iterator It(FPaths::ProjectContentDir(), Error);
				const std::filesystem::recursive_directory_iterator End;

				while (!Error && It != End)
				{
					if (It->is_regular_file(Error))
					{
						const FString Path = FPaths::ToUtf8(It->path());

						if (AnimBlueprintFile::IsAnimBlueprintPath(Path))
						{
							Paths.push_back(FAssetUtils::GetAssetKey(Path));
						}
					}

					if (!Error)
					{
						It.increment(Error);
					}
				}

				std::sort(Paths.begin(), Paths.end());

				if (Error)
				{
					ScanMessage = "Cannot read the asset folder: " + Error.message();
				}
			}

			if (ImGui::Selectable("None", CurrentPath.empty()))
			{
				FScopedPropertyEdit Change;
				Component->SetAnimBlueprint(FString());
			}

			for (const FString& Path : Paths)
			{
				ImGui::PushID(Path.c_str());

				if (ImGui::Selectable(GetAssetDisplayName(Path).c_str(), CurrentPath == Path))
				{
					FScopedPropertyEdit Change;
					Component->SetAnimBlueprint(Path);
				}

				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", Path.c_str());
				}

				ImGui::PopID();
			}

			if (!ScanMessage.empty())
			{
				ImGui::TextWrapped("%s", ScanMessage.c_str());
			}
			else if (Paths.empty())
			{
				ImGui::TextUnformatted("No .animblueprint files in Assets.");
			}

			ImGui::EndCombo();
		}

		if (!Component->GetAnimBlueprintPath().empty() && ImGui::SmallButton("Reload Animation Blueprint"))
		{
			Component->ReloadAnimBlueprint();
		}

		const FString& Error = Component->GetAnimBlueprintError();

		if (!Error.empty())
		{
			ImGui::TextWrapped("%s", Error.c_str());
		}
	}

	void DrawAnimationSlot(USkeletalMeshComponent* Component)
	{
		auto* Instance = Component->GetSingleNodeInstance();
		UAnimationAsset* Current = Instance ? Instance->GetCurrentAsset() : nullptr;

		const FString Name = Current ? GetAssetDisplayName(Current->GetAssetPath()) : "None";

		ImGui::SetNextItemWidth(-1.0f);
		if (!ImGui::BeginCombo("##SingleAnimAsset", Name.c_str()))
		{
			return;
		}

		if (ImGui::Selectable("None", Current == nullptr))
		{
			FScopedPropertyEdit Change;
			Component->SetAnimation(nullptr);
			Component->ResetPose();
			Component->RefreshBoneTransformsNow();
		}

		USkeletalMesh* Mesh = Component->GetSkeletalMesh();
		if (Mesh)
		{
			FString FilePath = FAssetUtils::ResolveAssetFilePath(Mesh->GetPath());

			if (FilePath.empty())
			{
				FilePath = Mesh->GetPath();
			}

			const std::filesystem::path Directory = std::filesystem::path(FilePath).parent_path();
			if (!Directory.empty() && std::filesystem::is_directory(Directory))
			{
				for (const auto& Entry : std::filesystem::directory_iterator(Directory))
				{
					if (!Entry.is_regular_file())
					{
						continue;
					}

					const FString Path = Entry.path().generic_string();
					if (!AnimSequenceFile::IsAnimSequencePath(Path))
					{
						continue;
					}

					ImGui::PushID(Path.c_str());

					if (ImGui::Selectable(GetAssetDisplayName(Path).c_str()))
					{
						FScopedPropertyEdit Change;
						if (UAnimSequence* Sequence = UAssetManager::LoadAnimSequence(Path))
						{
							Component->PlayAnimation(Sequence, true);
						}
					}
					ImGui::PopID();
				}
			}
		}
		ImGui::EndCombo();
	}

	void DrawMaterialSlots(UMeshComponent* Component)
	{
		TArray<UMeshComponent*> Components;
		Components.Add(Component);
		DrawMultiMaterialSlots(Components, Component->GetNumMaterials());
	}

	void DrawMultiSkeletalMeshSlot(const TArray<USkinnedMeshComponent*>& Comps)
	{
		if (Comps.IsEmpty())
			return;
		USkeletalMesh* First = Comps[0]->GetSkeletalMesh();
		bool bMixed = false;
		for (int32 i = 1; i < Comps.Num(); ++i)
		{
			if (Comps[i]->GetSkeletalMesh() != First)
			{
				bMixed = true;
				break;
			}
		}

		const FString CurrentPath = (!bMixed && First) ? First->GetPath() : "";
		const FString Preview = bMixed ? "Multiple Values"
		                               : (First ? (CurrentPath.empty() ? First->GetName() : GetAssetDisplayName(CurrentPath)) : "None");
		ImGui::SetNextItemWidth(-1.0f);
		if (!ImGui::BeginCombo("##MultiSkeletalMesh", Preview.c_str()))
		{
			return;
		}
		auto ApplyAll = [&](USkeletalMesh* Mesh)
		{
			for (USkinnedMeshComponent* Comp : Comps)
			{
				Comp->SetSkeletalMesh(Mesh);
			}
		};
		if (ImGui::Selectable("None", !bMixed && First == nullptr))
		{
			FScopedPropertyEdit Change;
			ApplyAll(nullptr);
		}
		for (TObjectIterator<USkeletalMesh> Itr; Itr; ++Itr)
		{
			const FString Path = Itr->GetPath();
			const bool bSelected = !bMixed && (*Itr == First);
			if (Path.empty() || (!Itr->IsSkeletalMeshAsset() && !bSelected))
				continue;
			ImGui::PushID(*Itr);
			if (ImGui::Selectable(GetAssetDisplayName(Path).c_str(), bSelected))
			{
				FScopedPropertyEdit Change;
				ApplyAll(*Itr);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", Path.c_str());
			ImGui::PopID();
		}
		for (const FString& ItemPath : UAssetManager::GetUnloadedAssetPaths(EAssetType::SkeletalMesh))
		{
			if (!SkeletalMeshAssetFile::IsAssetPath(ItemPath))
				continue;
			ImGui::PushID(ItemPath.c_str());
			if (ImGui::Selectable(GetAssetDisplayName(ItemPath).c_str(), false))
			{
				FScopedPropertyEdit Change;
				if (USkeletalMesh* Mesh = UAssetManager::GetAssetByPath<USkeletalMesh>(ItemPath))
					ApplyAll(Mesh);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", ItemPath.c_str());
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}

	void DrawMultiMaterialSlots(const TArray<UMeshComponent*>& MeshComps, int32 NumSlots)
	{
		if (MeshComps.IsEmpty() || NumSlots <= 0)
			return;
		if (!ImGui::CollapsingHeader("Materials", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		for (int32 Slot = 0; Slot < NumSlots; ++Slot)
		{
			ImGui::PushID(Slot);
			const FString SlotLabel = std::format("[{}] {}", Slot, MeshComps[0]->GetMaterialSlotName(Slot));
			const bool bOpen = ImGui::TreeNode(SlotLabel.c_str());

			bool bAnyOverride = false;
			for (UMeshComponent* MC : MeshComps)
			{
				if (MC->GetOverrideMaterial(Slot) != nullptr)
				{
					bAnyOverride = true;
					break;
				}
			}

			ImGui::SameLine();
			if (bAnyOverride)
			{
				ImGui::TextDisabled("Override");
				ImGui::SameLine();
				if (ImGui::SmallButton("Reset"))
				{
					FScopedPropertyEdit Change;
					for (UMeshComponent* MC : MeshComps)
					{
						MC->SetMaterial(Slot, nullptr);
					}
				}
			}
			else
			{
				ImGui::TextDisabled("Default");
			}

			if (BeginPropertyGridTable("MaterialAsset"))
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DrawPropertyGridLabel("Material");
				ImGui::TableSetColumnIndex(1);
				UMaterial* First = MeshComps[0]->GetMaterial(Slot);
				bool bMixed = false;
				for (UMeshComponent* MC : MeshComps)
					bMixed |= MC->GetMaterial(Slot) != First;
				DrawMaterialAssetSlot(First, "##MaterialAsset", [&](UMaterial* Picked)
				                      {
					FScopedPropertyEdit Change;
					for (UMeshComponent* MC : MeshComps) MC->SetMaterial(Slot, Picked); }, bAnyOverride, [&]()
				                      {
					FScopedPropertyEdit Change;
					for (UMeshComponent* MC : MeshComps) MC->SetMaterial(Slot, nullptr); }, bMixed);
				EndPropertyGridTable();
			}

			if (bOpen)
			{
				if (BeginPropertyGridTable("MultiMaterialProperties"))
				{
					auto DrawTexRow = [&](int32 TexSlot, const char* RowLabel)
					{
						UMaterial* FirstEff = MeshComps[0]->GetMaterial(Slot);
						UTexture2D* FirstTex = (FirstEff && FirstEff->Textures.IsValidIndex(TexSlot)) ? FirstEff->Textures[TexSlot] : nullptr;
						bool bTexMixed = false;
						for (int32 i = 1; i < MeshComps.Num(); ++i)
						{
							UMaterial* Eff = MeshComps[i]->GetMaterial(Slot);
							UTexture2D* Tex = (Eff && Eff->Textures.IsValidIndex(TexSlot)) ? Eff->Textures[TexSlot] : nullptr;
							if (Tex != FirstTex)
							{
								bTexMixed = true;
								break;
							}
						}
						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						DrawPropertyGridLabel(RowLabel);
						ImGui::TableSetColumnIndex(1);
						ImGui::PushID(TexSlot);
						DrawTexturePicker(FirstTex, "##MultiTex", [&](UTexture2D* Picked)
						                  {
							                  for (UMeshComponent* MC : MeshComps)
							                  {
								                  UMaterial* Eff = MC->GetMaterial(Slot);
								                  UMaterial* Over = MC->GetOverrideMaterial(Slot);
								                  SetMaterialTexture(MC, Slot, TexSlot, Picked, Eff, Over);
							                  } }, bTexMixed);
						ImGui::PopID();
					};
					DrawTexRow(0, "Texture");
					DrawTexRow(1, "Normal Map");

					UMaterial* FirstEff = MeshComps[0]->GetMaterial(Slot);
					const FVector4 FirstColor = FirstEff ? FirstEff->BaseColor : FVector4(1, 1, 1, 1);
					float FirstShininess = FirstEff ? FirstEff->Shininess : 32.0f;
					FVector2 FirstUV = FirstEff ? FirstEff->UVScrollSpeed : FVector2();
					int FirstSampler = FirstEff ? static_cast<int>(FirstEff->SamplerState) : 0;
					int FirstBlend = FirstEff ? static_cast<int>(FirstEff->BlendMode) : 0;

					bool bColorMixed = false, bShininessMixed = false, bUVMixed = false, bSamplerMixed = false, bBlendMixed = false;
					for (int32 i = 1; i < MeshComps.Num(); ++i)
					{
						UMaterial* E = MeshComps[i]->GetMaterial(Slot);
						const FVector4 C = E ? E->BaseColor : FVector4(1, 1, 1, 1);
						const float S = E ? E->Shininess : 32.0f;
						const FVector2 UV = E ? E->UVScrollSpeed : FVector2();
						const int Sm = E ? static_cast<int>(E->SamplerState) : 0;
						const int Bl = E ? static_cast<int>(E->BlendMode) : 0;
						if (std::abs(C.X - FirstColor.X) > 1e-4f || std::abs(C.Y - FirstColor.Y) > 1e-4f ||
						    std::abs(C.Z - FirstColor.Z) > 1e-4f || std::abs(C.W - FirstColor.W) > 1e-4f)
							bColorMixed = true;
						if (std::abs(S - FirstShininess) > 1e-4f)
							bShininessMixed = true;
						if (std::abs(UV.X - FirstUV.X) > 1e-4f || std::abs(UV.Y - FirstUV.Y) > 1e-4f)
							bUVMixed = true;
						if (Sm != FirstSampler)
							bSamplerMixed = true;
						if (Bl != FirstBlend)
							bBlendMixed = true;
					}

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					DrawPropertyGridLabel("Base Color");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-1.0f);
					FVector4 ColorVal = FirstColor;
					if (ImGui::ColorEdit4("##MultiBaseColor", &ColorVal.X))
					{
						FScopedPropertyEdit Change;
						for (UMeshComponent* MC : MeshComps)
						{
							if (UMaterial* Over = EnsureMaterialOverride(MC, Slot, MC->GetMaterial(Slot), MC->GetOverrideMaterial(Slot)))
								Over->BaseColor = ColorVal;
						}
					}
					if (bColorMixed)
						ImGui::TextDisabled("(Multiple Values)");

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					DrawPropertyGridLabel("Shininess");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-1.0f);
					float ShininessVal = FirstShininess;
					if (ImGui::DragFloat("##MultiShininess", &ShininessVal, 0.5f, 1.0f, 256.0f, bShininessMixed ? "Multiple Values" : "%.3f"))
					{
						FScopedPropertyEdit Change;
						for (UMeshComponent* MC : MeshComps)
						{
							if (UMaterial* Over = EnsureMaterialOverride(MC, Slot, MC->GetMaterial(Slot), MC->GetOverrideMaterial(Slot)))
								Over->Shininess = ShininessVal;
						}
					}

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					DrawPropertyGridLabel("UV Scroll");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-1.0f);
					FVector2 UVVal = FirstUV;
					if (ImGui::DragFloat2("##MultiUVScroll", &UVVal.X, 0.01f, 0.0f, 0.0f, bUVMixed ? "Multiple Values" : "%.3f"))
					{
						FScopedPropertyEdit Change;
						for (UMeshComponent* MC : MeshComps)
						{
							if (UMaterial* Over = EnsureMaterialOverride(MC, Slot, MC->GetMaterial(Slot), MC->GetOverrideMaterial(Slot)))
								Over->UVScrollSpeed = UVVal;
						}
					}

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					DrawPropertyGridLabel("Sampler");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::BeginCombo("##MultiSampler", bSamplerMixed ? "Multiple Values" : GetSamplerComboName(static_cast<ESamplerState>(FirstSampler))))
					{
						for (int i = 0; i < IM_ARRAYSIZE(SamplerComboValues); ++i)
						{
							const bool bSel = !bSamplerMixed && FirstSampler == static_cast<int>(SamplerComboValues[i]);
							if (ImGui::Selectable(SamplerComboNames[i], bSel))
							{
								FScopedPropertyEdit Change;
								for (UMeshComponent* MC : MeshComps)
								{
									if (UMaterial* Over = EnsureMaterialOverride(MC, Slot, MC->GetMaterial(Slot), MC->GetOverrideMaterial(Slot)))
										Over->SamplerState = SamplerComboValues[i];
								}
							}
						}
						ImGui::EndCombo();
					}

					const char* BlendItems[] = {"Opaque", "Masked", "Translucent", "Additive"};
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					DrawPropertyGridLabel("Blend Mode");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::BeginCombo("##MultiBlend", bBlendMixed ? "Multiple Values" : BlendItems[FirstBlend]))
					{
						for (int i = 0; i < IM_ARRAYSIZE(BlendItems); ++i)
						{
							const bool bSel = !bBlendMixed && FirstBlend == i;
							if (ImGui::Selectable(BlendItems[i], bSel))
							{
								FScopedPropertyEdit Change;
								for (UMeshComponent* MC : MeshComps)
								{
									if (UMaterial* Over = EnsureMaterialOverride(MC, Slot, MC->GetMaterial(Slot), MC->GetOverrideMaterial(Slot)))
									{
										Over->BlendMode = static_cast<EMaterialBlendMode>(i);
										Over->SyncLegacyStates();
									}
								}
							}
						}
						ImGui::EndCombo();
					}

					auto ApplyMaterial = [&](auto Set)
					{
						FScopedPropertyEdit Change;
						for (UMeshComponent* MC : MeshComps)
							if (UMaterial* Over = EnsureMaterialOverride(MC, Slot, MC->GetMaterial(Slot), MC->GetOverrideMaterial(Slot)))
								Set(*Over);
					};
					auto Row = [](const char* Label)
					{
						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						DrawPropertyGridLabel(Label);
						ImGui::TableSetColumnIndex(1);
						ImGui::SetNextItemWidth(-1.0f);
					};
					UMaterial* FirstMaterial = MeshComps[0]->GetMaterial(Slot);
					const int FirstShading = FirstMaterial ? static_cast<int>(FirstMaterial->ShadingModel) : 0;
					bool bShadingMixed = false, bTwoSidedMixed = false, bAnyMasked = false, bClipMixed = false;
					const bool FirstTwoSided = FirstMaterial && FirstMaterial->bTwoSided;
					const float FirstClip = FirstMaterial ? FirstMaterial->OpacityMaskClipValue : 0.333f;
					for (UMeshComponent* MC : MeshComps)
					{
						UMaterial* M = MC->GetMaterial(Slot);
						bShadingMixed |= (M ? static_cast<int>(M->ShadingModel) : 0) != FirstShading;
						bTwoSidedMixed |= (M && M->bTwoSided) != FirstTwoSided;
						bAnyMasked |= M && M->IsMasked();
						bClipMixed |= std::abs((M ? M->OpacityMaskClipValue : 0.333f) - FirstClip) > 1e-4f;
					}
					Row("Shading Model");
					const char* ShadingItems[] = {"Default Lit", "Unlit"};
					if (ImGui::BeginCombo("##ShadingModel", bShadingMixed ? "Multiple Values" : ShadingItems[FirstShading]))
					{
						for (int Index = 0; Index < IM_ARRAYSIZE(ShadingItems); ++Index)
							if (ImGui::Selectable(ShadingItems[Index], !bShadingMixed && Index == FirstShading))
								ApplyMaterial([&](UMaterial& M)
								              { M.ShadingModel = static_cast<EMaterialShadingModel>(Index); });
						ImGui::EndCombo();
					}
					Row("Two Sided");
					bool bTwoSided = bTwoSidedMixed ? false : FirstTwoSided;
					ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, bTwoSidedMixed);
					if (ImGui::Checkbox("##TwoSided", &bTwoSided))
						ApplyMaterial([&](UMaterial& M)
						              { M.bTwoSided = bTwoSided; });
					ImGui::PopItemFlag();
					if (bAnyMasked)
					{
						Row("Mask Clip");
						float Clip = FirstClip;
						if (ImGui::DragFloat("##MaskClip", &Clip, 0.01f, 0.0f, 1.0f, bClipMixed ? "Multiple Values" : "%.3f"))
							ApplyMaterial([&](UMaterial& M)
							              { M.OpacityMaskClipValue = std::clamp(Clip, 0.0f, 1.0f); });
					}

					EndPropertyGridTable();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
			ImGui::Separator();
		}
	}
}

// ---- 커스터마이즈 등록 (UE: 모듈 StartupModule에서 RegisterCustomClassLayout) ----
namespace
{
	using namespace DetailsPrivate;

	bool DrawPhysicsBody(UObject* Owner, void* Data, const UScriptStruct& Struct,
	                     const FPropertyMeta&, ImFont* Font)
	{
		auto& Body = *static_cast<FBodyInstance*>(Data);
		// Use Default Collision이 켜진 컴포넌트는 메시 에셋의 충돌을 따르므로 여기서 바꿀 수 없다 (UE와 같음).
		const auto* Component = Cast<UPrimitiveComponent>(Owner);
		const bool bDefaultCollision = Component && &Component->GetBodyInstance() == &Body && Component->UsesDefaultCollision();
		bool bChanged = FPropertyEditor::DrawCollisionSettings(Owner, Body, bDefaultCollision, Font);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "bNotifyRigidBodyCollision", Font);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "bSimulatePhysics", Font);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "bEnableGravity", Font);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "LinearDamping", Font);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "AngularDamping", Font);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "bOverrideMass", Font);
		ImGui::BeginDisabled(!Body.bOverrideMass);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "MassInKgOverride", Font);
		ImGui::EndDisabled();
		bChanged |= FPropertyEditor::DrawStructMember(Owner, Data, Struct, "PhysMaterialOverride", Font);
		return bChanged;
	}

	// 스크립트 컴포넌트: Lua 파일 지정·생성·열기 줄
	class FScriptComponentCustomization final : public IDetailCustomization
	{
	public:
		void CustomizeDetails(const TArray<UObject*>& Objects, ImFont* CustomFont) override
		{
			if (Objects.Num() == 1)
				DrawScriptSlot(static_cast<UScriptComponent*>(Objects[0]), CustomFont);
		}
	};

	// 스킨드/스켈레탈 메시 컴포넌트: 메시, 애님 블루프린트, 단일 애니메이션, 환경 충돌
	class FSkinnedMeshComponentCustomization final : public IDetailCustomization
	{
	public:
		void CustomizeDetails(const TArray<UObject*>& Objects, ImFont* CustomFont) override
		{
			TArray<USkinnedMeshComponent*> Components;
			for (UObject* Object : Objects)
				Components.Add(static_cast<USkinnedMeshComponent*>(Object));
			auto* Component = Components[0];
			auto* SkelComp = Objects.Num() == 1 ? Cast<USkeletalMeshComponent>(Component) : nullptr;
			const char* SkinnedHeader = SkelComp ? "Skeletal Mesh Component" : "Skinned Mesh Component";
			if (!ImGui::CollapsingHeader(SkinnedHeader, ImGuiTreeNodeFlags_DefaultOpen) || !BeginPropertyGridTable("SkinnedMeshProperties"))
				return;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel("Skeletal Mesh");
			ImGui::TableSetColumnIndex(1);
			DrawMultiSkeletalMeshSlot(Components);

			if (SkelComp)
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DrawPropertyGridLabel("Animation Blueprint");
				ImGui::TableSetColumnIndex(1);
				DrawAnimBlueprintSlot(SkelComp);

				const bool bUseBlueprint = !SkelComp->GetAnimBlueprintPath().empty();
				ImGui::BeginDisabled(bUseBlueprint);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DrawPropertyGridLabel("Single Anim Asset");
				ImGui::TableSetColumnIndex(1);
				DrawAnimationSlot(SkelComp);
				ImGui::EndDisabled();

				if (bUseBlueprint)
				{
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					ImGui::TableSetColumnIndex(1);
					ImGui::TextWrapped("Choose None in Animation Blueprint to use a single animation.");
				}

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DrawPropertyGridLabel("Collide with Environment");
				ImGui::TableSetColumnIndex(1);

				bool bEnabled = SkelComp->CollidesWithEnvironment();
				if (ImGui::Checkbox("##CollideWithEnvironment", &bEnabled))
				{
					FScopedPropertyEdit Change;
					SkelComp->SetCollideWithEnvironment(bEnabled);
				}
			}
			EndPropertyGridTable();
		}
	};

	// 파티클 시스템 컴포넌트: 포토 렌더 스타일 오버라이드
	class FParticleSystemComponentCustomization final : public IDetailCustomization
	{
	public:
		void CustomizeDetails(const TArray<UObject*>& Objects, ImFont*) override
		{
			if (Objects.IsEmpty())
				return;
			TArray<UParticleSystemComponent*> Components;
			Components.Reserve(Objects.Num());
			for (UObject* Object : Objects)
			{
				if (auto* Particle = Cast<UParticleSystemComponent>(Object))
					Components.Add(Particle);
			}
			if (Components.IsEmpty())
				return;

			if (!ImGui::CollapsingHeader("Particle Render Style", ImGuiTreeNodeFlags_DefaultOpen) ||
			    !BeginPropertyGridTable("ParticleRenderStyleProperties"))
				return;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel("Photo Render Style");
			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-1.0f);

			const EMaterialRenderStyle FirstStyle = Components[0]->PhotoRenderStyle;
			bool bMixed = false;
			for (int32 i = 1; i < Components.Num(); ++i)
			{
				if (Components[i]->PhotoRenderStyle != FirstStyle)
				{
					bMixed = true;
					break;
				}
			}
			const char* RenderStyleNames[] = { "Default", "Grayscale", "Painterly", "Sketch", "Pixel Art" };
			const int32 RawIdx = static_cast<int32>(FirstStyle);
			const char* Preview = bMixed
			    ? "Multiple Values"
			    : (RawIdx >= 0 && RawIdx < IM_ARRAYSIZE(RenderStyleNames) ? RenderStyleNames[RawIdx] : "Default");
			if (ImGui::BeginCombo("##ParticlePhotoRenderStyle", Preview))
			{
				for (int32 Idx = 0; Idx < IM_ARRAYSIZE(RenderStyleNames); ++Idx)
				{
					const bool bSelected = !bMixed && RawIdx == Idx;
					if (ImGui::Selectable(RenderStyleNames[Idx], bSelected) && !bSelected)
					{
						FScopedPropertyEdit Change;
						const auto NewStyle = static_cast<EMaterialRenderStyle>(Idx);
						for (UParticleSystemComponent* Comp : Components)
							Comp->PhotoRenderStyle = NewStyle;
					}
					if (bSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			EndPropertyGridTable();
		}
	};

	// 메시 컴포넌트: 머티리얼 슬롯과 텍스처, 렌더 상태
	class FMeshComponentCustomization final : public IDetailCustomization
	{
	public:
		void CustomizeDetails(const TArray<UObject*>& Objects, ImFont*) override
		{
			TArray<UMeshComponent*> Components;
			int32 MinMaterialSlots = INT_MAX;
			for (UObject* Object : Objects)
			{
				auto* Component = static_cast<UMeshComponent*>(Object);
				Components.Add(Component);
				MinMaterialSlots = (std::min)(MinMaterialSlots, Component->GetNumMaterials());
			}
			if (MinMaterialSlots > 0 && MinMaterialSlots != INT_MAX)
				DrawMultiMaterialSlots(Components, MinMaterialSlots);
		}
	};
}

namespace FDetailCustomizationRegistry
{
	void RegisterDefaultCustomizations()
	{
		static bool bRegistered = false;
		if (bRegistered)
			return;
		bRegistered = true;

		// 프로퍼티 타입 커스터마이즈: FBodyInstance는 UE Collision 카테고리 모양으로 그린다.
		FPropertyEditor::RegisterStructDrawer(FBodyInstance::StaticStruct(), &DrawPhysicsBody);

		// 클래스 커스터마이즈. 같은 객체에 여러 개가 맞으면 이 순서대로 그린다.
		RegisterCustomClassLayout(UScriptComponent::StaticClass(), std::make_unique<FScriptComponentCustomization>());
		RegisterCustomClassLayout(USkinnedMeshComponent::StaticClass(), std::make_unique<FSkinnedMeshComponentCustomization>());
		RegisterCustomClassLayout(UMeshComponent::StaticClass(), std::make_unique<FMeshComponentCustomization>());
		RegisterCustomClassLayout(UParticleSystemComponent::StaticClass(), std::make_unique<FParticleSystemComponentCustomization>());
		RegisterPhotoPuzzleDetailCustomizations();
	}
}
