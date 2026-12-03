#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/PropertyEditSession.h"

// 에셋 참조 프로퍼티의 슬롯과 피커 (UE의 IPropertyTypeCustomization / SObjectPropertyEntryBox에 해당).
namespace DetailsPrivate
{
	bool DrawTextureSlot(UMaterial** MaterialPtr, int32 SlotIndex)
	{
		bool bChanged = false;
		const float ThumbnailSize = EditorStyle::Scale(64.0f);

		UMaterial* Material = *MaterialPtr;
		UTexture2D* Texture = nullptr;
		if (Material && SlotIndex < static_cast<int32>(Material->Textures.Num()))
		{
			Texture = Material->Textures[SlotIndex];
		}

		ImGui::PushID(SlotIndex);

		if (Texture && Texture->GetResource())
		{
			ImGui::Image(
			    (ImTextureID)Texture->GetResource()->GetSRV(),
			    {ThumbnailSize, ThumbnailSize});
		}
		else
		{
			ImGui::Button("Empty", {ThumbnailSize, ThumbnailSize});
		}

		// 바로 위 위젯이 드롭을 받는다
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Texture))
			{
				UTexture2D* DroppedTexture = *static_cast<UTexture2D**>(Payload->Data);

				// 머티리얼이 없으면 기본 머티리얼에서 시작한다
				if (!Material)
				{
					Material = UMaterial::CreateInstance(UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"));
					*MaterialPtr = Material;
				}
				// 공유 에셋이면 지금 복제한다.
				// 이 시점까지 미루면 손대지 않은 오브젝트는 계속 공유 에셋을 쓴다.
				else if (Material->bIsInstance == false)
				{
					Material = UMaterial::CreateInstance(Material);
					*MaterialPtr = Material;
				}

				if (Material)
				{
					// 슬롯이 배열 범위 밖이면 그 자리까지 늘려 준다
					while (Material->Textures.Num() <= SlotIndex)
					{
						Material->Textures.Add(nullptr);
					}

					Material->Textures[SlotIndex] = DroppedTexture;
					Texture = DroppedTexture;
					bChanged = true;
				}
			}
			ImGui::EndDragDropTarget();
		}

		ImGui::SameLine();

		ImGui::BeginGroup();
		ImGui::Text("Slot %d", SlotIndex);

		if (Texture)
		{
			ImGui::TextWrapped("%s", Texture->GetPath().c_str());
		}
		else
		{
			ImGui::TextDisabled("(Empty)");
		}
		ImGui::EndGroup();

		ImGui::PopID();

		return bChanged;
	}

	bool DrawFontPicker(UFont* Current, bool bMixed, const std::function<void(UFont*)>& OnPick)
	{
		bool bChanged = false;
		if (bMixed)
			Current = nullptr;

		FString CurrentPath = Current ? Current->GetPath() : "";
		FString CurrentFileName = bMixed ? "Multiple Values" : (Current ? GetAssetDisplayName(CurrentPath) : "None");

		ImGui::SetNextItemWidth(-1.0f);

		bool bOpen = ImGui::BeginCombo("##Font", CurrentFileName.c_str());
		if (ImGui::IsItemHovered() && Current)
		{
			ImGui::SetTooltip("%s", CurrentPath.c_str());
		}

		if (bOpen)
		{
			if (ImGui::Selectable("None", !bMixed && !Current) && (bMixed || Current))
			{
				OnPick(nullptr);
				bChanged = true;
			}

			for (TObjectIterator<UFont> Itr; Itr; ++Itr)
			{
				bool bSelected = (*Itr == Current);

				FString ItemPath = Itr->GetPath();
				FString ItemFileName = GetAssetDisplayName(ItemPath);

				ImGui::PushID(*Itr);

				if (ImGui::Selectable(ItemFileName.c_str(), bSelected))
				{
					if (ImGui::IsItemHovered())
					{
						ImGui::SetTooltip("%s", ItemPath.c_str());
					}

					OnPick(*Itr);
					bChanged = true;
				}
				ImGui::PopID();
				if (bSelected)
					ImGui::SetItemDefaultFocus();
			}

			// 아직 로드되지 않은 폰트는 경로만 보여 주고 고를 때 로드한다
			for (const FString& ItemPath : UAssetManager::GetUnloadedAssetPaths(EAssetType::Font))
			{
				ImGui::PushID(ItemPath.c_str());
				if (ImGui::Selectable(GetAssetDisplayName(ItemPath).c_str(), false))
				{
					if (UFont* Font = UAssetManager::GetAssetByPath<UFont>(ItemPath))
					{
						OnPick(Font);
						bChanged = true;
					}
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", ItemPath.c_str());
				}
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		return bChanged;
	}

	FPropertyEditor::FAssetSlotCallbacks& GetAssetSlotCallbacks()
	{
		static FPropertyEditor::FAssetSlotCallbacks Callbacks;
		return Callbacks;
	}

	// 메시 드롭다운에 보일 메시인지. 에디터 내부용 엔진 리소스(기즈모, 카메라 모델 등)는 숨기고
	// 키로만 등록된 기본 도형은 사용자가 쓰는 것만 남긴다.
	bool IsPickableStaticMesh(const FString& Path)
	{
		if (Path.empty() || Path.rfind("Engine/", 0) == 0)
		{
			return false;
		}
		if (std::filesystem::path(Path).has_extension())
		{
			return true;
		}
		for (const char* BasicShape : {"Cube", "Sphere", "Cone", "Cylinder", "Plane", "Torus"})
		{
			if (Path == BasicShape)
			{
				return true;
			}
		}
		return false;
	}

	// 콘텐츠 드로어에서 끌어온 경로를 스태틱 메시로 불러온다 (아직 안 읽은 .obj / 베이크된 FBX 포함).
	UStaticMesh* LoadStaticMeshForSlot(const FString& Path)
	{
		if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(Path))
		{
			return Mesh;
		}
		if (std::filesystem::path(FPaths::FromUtf8(Path)).extension() == ".obj")
		{
			return UAssetManager::LoadObjStaticMesh(Path);
		}
		FString Error;
		return Cast<UStaticMesh>(UAssetManager::LoadFbxMesh(Path, Error));
	}

	// UE의 에셋 슬롯과 같은 모양: 왼쪽 썸네일(끌어다 놓기, 더블클릭으로 에디터 열기) + 오른쪽 드롭다운.
	bool DrawMeshPicker(UStaticMesh* Current, bool bMixed, const std::function<void(UStaticMesh*)>& OnPick)
	{
		bool bChanged = false;
		if (bMixed)
			Current = nullptr;
		const FString CurrentPath = Current ? Current->GetPath() : "";
		const FString CurrentFileName = bMixed ? "Multiple Values" : (Current ? GetAssetDisplayName(CurrentPath) : "None");
		const FPropertyEditor::FAssetSlotCallbacks& Callbacks = GetAssetSlotCallbacks();

		auto Assign = [&](UStaticMesh* Mesh)
		{
			if (!bMixed && Mesh == Current)
			{
				return;
			}
			OnPick(Mesh);
			bChanged = true;
		};
		auto AcceptMeshDrop = [&]()
		{
			if (!ImGui::BeginDragDropTarget())
			{
				return;
			}
			if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::StaticMesh))
			{
				if (UStaticMesh* Dropped = LoadStaticMeshForSlot(static_cast<const char*>(Payload->Data)))
				{
					Assign(Dropped);
				}
			}
			ImGui::EndDragDropTarget();
		};

		// 썸네일 타일
		const float TileSize = EditorStyle::Scale(64.0f);
		const float StripeHeight = EditorStyle::Scale(3.0f);
		const ImVec2 TileMin = ImGui::GetCursorScreenPos();
		const ImVec2 TileMax(TileMin.x + TileSize, TileMin.y + TileSize);
		ImGui::InvisibleButton("##MeshThumbnail", ImVec2(TileSize, TileSize));
		const bool bTileHovered = ImGui::IsItemHovered();
		if (bTileHovered && Current && !CurrentPath.empty() && Callbacks.Open && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
		{
			Callbacks.Open(CurrentPath);
		}
		if (bTileHovered && !ImGui::GetDragDropPayload())
		{
			if (Current)
				ImGui::SetTooltip("%s\nDouble-click to open in the Static Mesh Editor.", CurrentPath.c_str());
			else
				ImGui::SetTooltip("Drag a static mesh here from the Content Drawer.");
		}
		AcceptMeshDrop();

		ImDrawList* DrawList = ImGui::GetWindowDrawList();
		const float Rounding = EditorStyle::Scale(3.0f);
		DrawList->AddRectFilled(TileMin, TileMax, ImGui::GetColorU32(ImGuiCol_FrameBg), Rounding);
		const ImTextureID Thumbnail = (Current && Callbacks.Thumbnail) ? Callbacks.Thumbnail(CurrentPath) : ImTextureID_Invalid;
		if (Thumbnail != ImTextureID_Invalid)
		{
			const float Pad = EditorStyle::Scale(2.0f);
			DrawList->AddImage(Thumbnail, ImVec2(TileMin.x + Pad, TileMin.y + Pad), ImVec2(TileMax.x - Pad, TileMax.y - StripeHeight - Pad));
		}
		else if (Current)
		{
			// 파일이 없는 기본 도형이거나 썸네일을 아직 렌더하지 않았다.
			if (const ImTextureID Icon = ViewportToolbarWidgets::GetIcon("StaticMesh"); Icon != ImTextureID_Invalid)
			{
				const float IconSize = TileSize * 0.45f;
				const ImVec2 IconMin(TileMin.x + (TileSize - IconSize) * 0.5f, TileMin.y + (TileSize - StripeHeight - IconSize) * 0.5f);
				DrawList->AddImage(Icon, IconMin, ImVec2(IconMin.x + IconSize, IconMin.y + IconSize), ImVec2(0, 0), ImVec2(1, 1),
				                   ImGui::GetColorU32(ImGuiCol_TextDisabled));
			}
		}
		if (Current)
		{
			// 에셋 종류 색 띠 (콘텐츠 드로어 카드와 같은 색)
			DrawList->AddRectFilled(ImVec2(TileMin.x, TileMax.y - StripeHeight), TileMax, EditorColor::AssetStaticMesh, Rounding,
			                        ImDrawFlags_RoundCornersBottom);
		}
		DrawList->AddRect(TileMin, TileMax, ImGui::GetColorU32(bTileHovered ? ImGuiCol_ButtonHovered : ImGuiCol_Border), Rounding);

		// 드롭다운. 타일 높이의 가운데에 놓는다 (그룹으로 묶어 줄 높이는 타일이 정한다).
		ImGui::SameLine();
		ImGui::BeginGroup();
		const float ComboOffset = (TileSize - ImGui::GetFrameHeight()) * 0.5f - ImGui::GetStyle().ItemSpacing.y;
		if (ComboOffset > 0.0f)
		{
			ImGui::Dummy(ImVec2(0.0f, ComboOffset));
		}
		ImGui::SetNextItemWidth(-1.0f);
		const bool bOpen = ImGui::BeginCombo("##StaticMesh", CurrentFileName.c_str(), ImGuiComboFlags_HeightLarge);
		if (ImGui::IsItemHovered() && Current && !ImGui::GetDragDropPayload())
		{
			ImGui::SetTooltip("%s", CurrentPath.c_str());
		}
		AcceptMeshDrop();

		if (bOpen)
		{
			// UE의 에셋 선택 메뉴처럼 위에 현재 에셋 동작, 아래에 검색과 목록을 둔다.
			ImGui::SeparatorText("Current Asset");
			if (ImGui::MenuItem("Edit", nullptr, false, Current && !CurrentPath.empty() && Callbacks.Open))
			{
				Callbacks.Open(CurrentPath);
			}
			if (ImGui::MenuItem("Clear", nullptr, false, bMixed || Current != nullptr))
			{
				Assign(nullptr);
			}

			ImGui::SeparatorText("Browse");
			static char Search[128] = {};
			if (ImGui::IsWindowAppearing())
			{
				Search[0] = '\0';
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##MeshSearch", "Search Assets", Search, sizeof(Search));
			const FString Filter = ToLowerCopy(Search);
			auto Matches = [&](const FString& Path)
			{
				return IsPickableStaticMesh(Path) && (Filter.empty() || ToLowerCopy(GetAssetDisplayName(Path)).find(Filter) != FString::npos);
			};

			UStaticMesh* Picked = nullptr;
			bool bPicked = false;
			ImGui::BeginChild("##MeshList", ImVec2(0.0f, EditorStyle::Scale(240.0f)));
			for (TObjectIterator<UStaticMesh> Itr; Itr; ++Itr)
			{
				const FString ItemPath = Itr->GetPath();
				if (!Matches(ItemPath))
				{
					continue;
				}
				const bool bSelected = (*Itr == Current);
				ImGui::PushID(*Itr);
				if (ImGui::Selectable(GetAssetDisplayName(ItemPath).c_str(), bSelected))
				{
					Picked = *Itr;
					bPicked = true;
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", ItemPath.c_str());
				}
				if (bSelected)
				{
					ImGui::SetItemDefaultFocus();
				}
				ImGui::PopID();
			}

			// 아직 로드되지 않은 메시는 경로만 보여 주고 고를 때 로드한다
			for (const FString& ItemPath : UAssetManager::GetUnloadedAssetPaths(EAssetType::StaticMesh))
			{
				if (!Matches(ItemPath))
				{
					continue;
				}
				ImGui::PushID(ItemPath.c_str());
				if (ImGui::Selectable(GetAssetDisplayName(ItemPath).c_str(), false))
				{
					Picked = UAssetManager::GetAssetByPath<UStaticMesh>(ItemPath);
					bPicked = Picked != nullptr;
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", ItemPath.c_str());
				}
				ImGui::PopID();
			}
			ImGui::EndChild();

			// 목록이 자식 창 안에 있어 Selectable이 콤보를 자동으로 닫지 않으므로 직접 닫는다.
			if (bPicked)
			{
				Assign(Picked);
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndCombo();
		}
		ImGui::EndGroup();
		return bChanged;
	}

	// 콘텐츠 폴더의 에셋 파일을 고르는 콤보박스 (드래그 앤 드롭 지원).
	// static 캐시는 T마다 따로 생기므로 에셋 종류끼리 목록이 섞이지 않는다.
	template <typename T>
	bool DrawAssetFilePicker(T* Current, bool bMixed, const char* Id, const std::function<void(T*)>& OnPick,
	                         const char* PayloadType, bool (*IsAssetPath)(const FString&), T* (*LoadAsset)(const FString&),
	                         const char* EmptyMessage)
	{
		static std::vector<FString> Paths;
		static FString ScanMessage;

		if (bMixed)
		{
			Current = nullptr;
		}
		const FString CurrentPath = Current ? Current->GetAssetPath() : "";
		const FString CurrentName = bMixed ? "Multiple Values"
		                                   : (Current ? (CurrentPath.empty() ? Current->GetName() : GetAssetDisplayName(CurrentPath)) : "None");

		bool bChanged = false;
		auto Apply = [&](T* NewAsset)
		{
			if (!bMixed && NewAsset == Current)
			{
				return;
			}
			OnPick(NewAsset);
			bChanged = true;
		};

		ImGui::SetNextItemWidth(-1.0f);
		const bool bOpen = ImGui::BeginCombo(Id, CurrentName.c_str());
		if (ImGui::IsItemHovered() && !CurrentPath.empty() && !ImGui::GetDragDropPayload())
		{
			ImGui::SetTooltip("%s", CurrentPath.c_str());
		}

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(PayloadType))
			{
				const FString DroppedPath(static_cast<const char*>(Payload->Data));
				if (T* Dropped = LoadAsset(DroppedPath))
				{
					Apply(Dropped);
				}
			}
			ImGui::EndDragDropTarget();
		}

		if (!bOpen)
		{
			return bChanged;
		}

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
					if (IsAssetPath(Path))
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

		if (ImGui::Selectable("None", !bMixed && Current == nullptr))
		{
			Apply(nullptr);
		}

		const FString CurrentKey = CurrentPath.empty() ? FString() : FAssetUtils::GetAssetKey(CurrentPath);
		for (const FString& Path : Paths)
		{
			ImGui::PushID(Path.c_str());
			const bool bSelected = !CurrentKey.empty() && CurrentKey == Path;
			if (ImGui::Selectable(GetAssetDisplayName(Path).c_str(), bSelected))
			{
				if (T* Picked = LoadAsset(Path))
				{
					Apply(Picked);
				}
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%s", Path.c_str());
			}
			if (bSelected)
			{
				ImGui::SetItemDefaultFocus();
			}
			ImGui::PopID();
		}

		if (!ScanMessage.empty())
		{
			ImGui::TextWrapped("%s", ScanMessage.c_str());
		}
		else if (Paths.empty())
		{
			ImGui::TextUnformatted(EmptyMessage);
		}

		ImGui::EndCombo();
		return bChanged;
	}

	// PhysicalMaterial 에셋
	bool DrawPhysicalMaterialPicker(UPhysicalMaterial* Current, bool bMixed, const char* Id, const std::function<void(UPhysicalMaterial*)>& OnPick)
	{
		return DrawAssetFilePicker<UPhysicalMaterial>(Current, bMixed, Id, OnPick, EditorDragDrop::PhysicalMaterial,
		                                              &UPhysicalMaterial::IsPhysicalMaterialPath, &UAssetManager::LoadPhysicalMaterial,
		                                              "No physical material (.physmat) files in Assets.");
	}

	// ParticleSystem Template
	bool DrawParticleSystemPicker(UParticleSystem* Current, bool bMixed, const char* Id, const std::function<void(UParticleSystem*)>& OnPick)
	{
		return DrawAssetFilePicker<UParticleSystem>(Current, bMixed, Id, OnPick, EditorDragDrop::ParticleSystem,
		                                            &ParticleSystemFile::IsParticleSystemPath, &UAssetManager::LoadParticleSystem,
		                                            "No particle system files in Assets.");
	}

	void ApplyParticleTemplate(UObject* Owner, UParticleSystem** TemplatePtr, UParticleSystem* NewTemplate)
	{
		if (UParticleSystemComponent* Component = Cast<UParticleSystemComponent>(Owner))
			Component->SetTemplate(NewTemplate);
		else
			*TemplatePtr = NewTemplate;
	}

	bool DrawParticleSystemSlot(UObject* Owner, UParticleSystem** TemplatePtr)
	{
		return DrawParticleSystemPicker(*TemplatePtr, false, "##ParticleSystem",
		                                [Owner, TemplatePtr](UParticleSystem* Picked)
		                                { ApplyParticleTemplate(Owner, TemplatePtr, Picked); });
	}

	UMaterial* EnsureMaterialOverride(UMeshComponent* MeshComponent, int32 Slot, UMaterial* Effective, UMaterial* Override)
	{
		// 이 컴포넌트 전용 인스턴스가 아니면 지금 적용 중인 머티리얼을 복제해서 덮어쓰기로 만든다.
		// 메시의 머티리얼은 같은 메시를 쓰는 모든 액터가 공유하므로 직접 고치면 안 된다.
		if (Override && Override->bIsInstance)
			return Override;

		UMaterial* Source = Effective ? Effective : UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");

		Override = UMaterial::CreateInstance(Source);
		MeshComponent->SetMaterial(Slot, Override);

		return Override;
	}

	bool SetMaterialTexture(UMeshComponent* MeshComponent, int32 MaterialSlot, int32 TextureSlot, UTexture2D* Texture, UMaterial*& Effective, UMaterial*& Override)
	{
		UTexture2D* Current{Effective && Effective->Textures.IsValidIndex(TextureSlot) ? Effective->Textures[TextureSlot] : nullptr};
		if (Current == Texture)
		{
			return false;
		}

		FScopedPropertyEdit Change;
		Override = EnsureMaterialOverride(MeshComponent, MaterialSlot, Effective, Override);
		if (!Override)
		{
			return false;
		}

		while (!Override->Textures.IsValidIndex(TextureSlot))
		{
			Override->Textures.Add(nullptr);
		}
		Override->Textures[TextureSlot] = Texture;
		Effective = Override;
		return true;
	}

	bool DrawTexturePicker(UTexture2D* Current, const char* Label,
	                       const std::function<void(UTexture2D*)>& OnPick, bool bMixed)
	{
		if (bMixed)
			Current = nullptr;
		const float ThumbnailSize{EditorStyle::Scale(64.0f)};
		const float ItemThumbnailSize{EditorStyle::Scale(24.0f)};

		bool bChanged{false};

		if (Current && Current->GetResource())
		{
			ImGui::Image((ImTextureID)Current->GetResource()->GetSRV(), {ThumbnailSize, ThumbnailSize});
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%s", Current->GetPath().c_str());
			}
		}
		else
		{
			ImGui::Button("Empty", {ThumbnailSize, ThumbnailSize});
		}

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* Payload{ImGui::AcceptDragDropPayload(EditorDragDrop::Texture)})
			{
				UTexture2D* DroppedTexture{*static_cast<UTexture2D**>(Payload->Data)};
				if (bMixed || DroppedTexture != Current)
				{
					OnPick(DroppedTexture);
					bChanged = true;
				}
			}
			ImGui::EndDragDropTarget();
		}

		const FString CurrentPath{Current ? Current->GetPath() : ""};
		const FString CurrentFileName{bMixed ? "Multiple Values" : (Current ? GetAssetDisplayName(CurrentPath) : "None")};

		ImGui::SetNextItemWidth(-1.0f);
		const bool bOpen{ImGui::BeginCombo(Label, CurrentFileName.c_str())};
		if (ImGui::IsItemHovered() && Current)
		{
			ImGui::SetTooltip("%s", CurrentPath.c_str());
		}

		if (bOpen)
		{
			if (ImGui::Selectable("None", !bMixed && Current == nullptr) && (bMixed || Current != nullptr))
			{
				OnPick(nullptr);
				bChanged = true;
			}

			// 경로 없는 런타임 텍스처(렌더타겟 등)는 목록에서 뺀다.
			for (TObjectIterator<UTexture2D> Iterator{}; Iterator; ++Iterator)
			{
				UTexture2D* ItemTexture{*Iterator};
				if (!ItemTexture->GetResource() || ItemTexture->GetPath().empty())
				{
					continue;
				}

				const bool bSelected{!bMixed && ItemTexture == Current};
				const FString ItemPath{ItemTexture->GetPath()};
				const FString ItemFileName{GetAssetDisplayName(ItemPath)};

				ImGui::PushID(ItemTexture);
				ImGui::Image((ImTextureID)ItemTexture->GetResource()->GetSRV(), {ItemThumbnailSize, ItemThumbnailSize});
				ImGui::SameLine();
				if (ImGui::Selectable(ItemFileName.c_str(), bSelected, ImGuiSelectableFlags_None, {0.0f, ItemThumbnailSize}) && !bSelected)
				{
					OnPick(ItemTexture);
					bChanged = true;
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", ItemPath.c_str());
				}
				if (bSelected)
				{
					ImGui::SetItemDefaultFocus();
				}
				ImGui::PopID();
			}

			// 아직 로드되지 않은 텍스처는 썸네일 없이 경로만 보여 주고 고를 때 로드한다
			for (const FString& ItemPath : UAssetManager::GetUnloadedAssetPaths(EAssetType::Texture))
			{
				ImGui::PushID(ItemPath.c_str());
				ImGui::Dummy({ItemThumbnailSize, ItemThumbnailSize});
				ImGui::SameLine();
				if (ImGui::Selectable(GetAssetDisplayName(ItemPath).c_str(), false, ImGuiSelectableFlags_None, {0.0f, ItemThumbnailSize}))
				{
					if (UTexture2D * ItemTexture{UAssetManager::GetAssetByPath<UTexture2D>(ItemPath)})
					{
						OnPick(ItemTexture);
						bChanged = true;
					}
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", ItemPath.c_str());
				}
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}

		return bChanged;
	}

	void DrawMaterialTextureSlot(UMeshComponent* MeshComponent, int32 MaterialSlot, int32 TextureSlot, const char* Label, UMaterial*& Effective, UMaterial*& Override)
	{
		const float ThumbnailSize{EditorStyle::Scale(64.0f)};
		const float ItemThumbnailSize{EditorStyle::Scale(24.0f)};
		UTexture2D* Texture{Effective && Effective->Textures.IsValidIndex(TextureSlot) ? Effective->Textures[TextureSlot] : nullptr};

		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		DrawPropertyGridLabel(Label);
		ImGui::TableSetColumnIndex(1);
		ImGui::PushID(TextureSlot);

		DrawTexturePicker(Texture, "##Texture",
		                  [&](UTexture2D* Picked)
		                  {
			                  SetMaterialTexture(MeshComponent, MaterialSlot, TextureSlot, Picked, Effective, Override);
		                  });

		ImGui::PopID();
	}

	// 메시 컴포넌트의 머티리얼 슬롯을 한 줄씩 그린다.
	// 텍스처를 드롭하면 그 슬롯의 덮어쓰기에 반영하고, 메시 에셋의 머티리얼은 건드리지 않는다.
	FString GetMaterialDisplayName(const UMaterial* Material)
	{
		if (!Material)
			return "None";
		if (!Material->GetPath().empty())
			return std::filesystem::path(Material->GetPath()).stem().string();
		if (Material->bIsInstance)
		{
			if (const UMaterial* Base = Material->GetBaseAsset(); Base && !Base->GetPath().empty())
				return std::filesystem::path(Base->GetPath()).stem().string() + " (Instance)";
			return "Material Instance";
		}
		return "Material";
	}

	// UE 머티리얼 슬롯과 같은 모양: 왼쪽 3D 썸네일(끌어다 놓기, 더블클릭으로 머티리얼 에디터) + 오른쪽 드롭다운(검색·항목별 썸네일).
	// 바뀌면 OnPick(nullptr 포함)을 부르고 true. bShowReset이면 메뉴에 Reset(메시 기본값으로)을 둔다.
	bool DrawMaterialAssetSlot(UMaterial* Current, const char* Id, const std::function<void(UMaterial*)>& OnPick,
	                           bool bShowReset, const std::function<void()>& OnReset, bool bMixed)
	{
		if (bMixed)
			Current = nullptr;
		bool bChanged = false;
		const FPropertyEditor::FAssetSlotCallbacks& Callbacks = GetAssetSlotCallbacks();
		const FString CurrentPath = Current ? Current->GetPath() : "";
		// 인스턴스는 경로가 없으므로 기준 에셋의 썸네일·에디터를 쓴다
		const UMaterial* BaseAsset = Current ? Current->GetBaseAsset() : nullptr;
		const FString BasePath = BaseAsset ? BaseAsset->GetPath() : "";
		const bool bCanEdit = !BasePath.empty() && MaterialFile::IsMaterialPath(BasePath) && Callbacks.Open;

		auto Pick = [&](UMaterial* Material)
		{
			OnPick(Material);
			bChanged = true;
		};
		auto AcceptDrop = [&]()
		{
			if (!ImGui::BeginDragDropTarget())
				return;
			if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Material))
			{
				if (UMaterial* Dropped = UAssetManager::Get().LoadMaterial(static_cast<const char*>(Payload->Data)))
					Pick(Dropped);
			}
			ImGui::EndDragDropTarget();
		};

		ImGui::PushID(Id);
		const float TileSize = EditorStyle::Scale(50.0f);
		const float StripeHeight = EditorStyle::Scale(3.0f);
		const float ItemThumbSize = EditorStyle::Scale(24.0f);
		const ImVec2 TileMin = ImGui::GetCursorScreenPos();
		const ImVec2 TileMax(TileMin.x + TileSize, TileMin.y + TileSize);
		ImGui::InvisibleButton("##MaterialThumbnail", ImVec2(TileSize, TileSize));
		const bool bTileHovered = ImGui::IsItemHovered();
		if (bTileHovered && bCanEdit && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			Callbacks.Open(BasePath);
		if (bTileHovered && !ImGui::GetDragDropPayload())
		{
			if (Current)
				ImGui::SetTooltip("%s%s", BasePath.empty() ? GetMaterialDisplayName(Current).c_str() : BasePath.c_str(),
				                  bCanEdit ? "\nDouble-click to open in the Material Editor." : "");
			else
				ImGui::SetTooltip("Drag a material (.mat) here from the Content Drawer.");
		}
		AcceptDrop();

		auto DrawTile = [](ImDrawList* DrawList, const ImVec2& Min, float Size, ImTextureID Thumb, const UMaterial* Fallback, bool bHovered)
		{
			const ImVec2 Max(Min.x + Size, Min.y + Size);
			const float Rounding = EditorStyle::Scale(3.0f);
			const float Stripe = std::max(2.0f, EditorStyle::Scale(Size >= 40.0f ? 3.0f : 2.0f));
			DrawList->AddRectFilled(Min, Max, ImGui::GetColorU32(ImGuiCol_FrameBg), Rounding);
			const ImVec2 ImageMax(Max.x, Max.y - Stripe);
			if (Thumb != ImTextureID_Invalid)
			{
				DrawList->AddImageRounded(Thumb, Min, ImageMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, Rounding, ImDrawFlags_RoundCornersTop);
			}
			else if (Fallback)
			{
				// 썸네일을 아직 찍지 않았으면 기본 색 원으로 대신한다
				const ImU32 Tint = ImGui::ColorConvertFloat4ToU32(ImVec4(std::clamp(Fallback->BaseColor.X, 0.0f, 1.0f),
				                                                         std::clamp(Fallback->BaseColor.Y, 0.0f, 1.0f),
				                                                         std::clamp(Fallback->BaseColor.Z, 0.0f, 1.0f),
				                                                         std::clamp(Fallback->BaseColor.W, 0.25f, 1.0f)));
				const ImVec2 Center((Min.x + ImageMax.x) * 0.5f, (Min.y + ImageMax.y) * 0.5f);
				DrawList->AddCircleFilled(Center, std::min(ImageMax.x - Min.x, ImageMax.y - Min.y) * 0.38f, Tint, 24);
			}
			// 에셋 종류 색 띠 (콘텐츠 드로어 카드와 같은 색)
			DrawList->AddRectFilled(ImVec2(Min.x, Max.y - Stripe), Max, EditorColor::AssetMaterial, Rounding, ImDrawFlags_RoundCornersBottom);
			DrawList->AddRect(Min, Max, ImGui::GetColorU32(bHovered ? ImGuiCol_ButtonHovered : ImGuiCol_Border), Rounding);
		};
		auto Thumbnail = [&](const FString& Path)
		{
			return (!Path.empty() && Callbacks.Thumbnail) ? Callbacks.Thumbnail(Path) : ImTextureID_Invalid;
		};

		ImDrawList* DrawList = ImGui::GetWindowDrawList();
		DrawTile(DrawList, TileMin, TileSize, Thumbnail(BasePath), Current, bTileHovered);

		// 드롭다운. 타일 높이의 가운데에 놓는다.
		ImGui::SameLine();
		ImGui::BeginGroup();
		const float ComboOffset = (TileSize - ImGui::GetFrameHeight()) * 0.5f - ImGui::GetStyle().ItemSpacing.y;
		if (ComboOffset > 0.0f)
			ImGui::Dummy(ImVec2(0.0f, ComboOffset));
		ImGui::SetNextItemWidth(-1.0f);
		const bool bOpen = ImGui::BeginCombo("##Material", (bMixed ? FString("Multiple Values") : GetMaterialDisplayName(Current)).c_str(), ImGuiComboFlags_HeightLarge);
		if (ImGui::IsItemHovered() && !BasePath.empty() && !ImGui::GetDragDropPayload())
			ImGui::SetTooltip("%s", BasePath.c_str());
		AcceptDrop();

		if (bOpen)
		{
			ImGui::SeparatorText("Current Asset");
			if (ImGui::MenuItem("Clear", nullptr, false, bMixed || Current != nullptr))
				Pick(nullptr);
			if (ImGui::MenuItem("Edit", nullptr, false, bCanEdit))
				Callbacks.Open(BasePath);
			if (bShowReset && ImGui::MenuItem("Reset to Mesh Default") && OnReset)
			{
				OnReset();
				bChanged = true;
			}

			ImGui::SeparatorText("Browse");
			static char Search[128] = {};
			if (ImGui::IsWindowAppearing())
			{
				Search[0] = '\0';
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##MaterialSearch", "Search Materials", Search, sizeof(Search));
			const FString Filter = ToLowerCopy(Search);

			UMaterial* Picked = nullptr;
			bool bPicked = false;
			ImGui::BeginChild("##MaterialList", ImVec2(0.0f, EditorStyle::Scale(240.0f)));
			for (const FString& Path : UAssetManager::GetAllMaterialAssetPaths())
			{
				if (!Filter.empty() && ToLowerCopy(Path).find(Filter) == FString::npos)
					continue;
				const bool bSelected = !BasePath.empty() && FAssetUtils::GetAssetKey(BasePath) == FAssetUtils::GetAssetKey(Path);
				ImGui::PushID(Path.c_str());
				const ImVec2 ItemMin = ImGui::GetCursorScreenPos();
				ImGui::Dummy(ImVec2(ItemThumbSize, ItemThumbSize));
				DrawTile(ImGui::GetWindowDrawList(), ItemMin, ItemThumbSize, Thumbnail(Path),
				         Cast<UMaterial>(UAssetManager::FindLoadedAsset(Path)), bSelected);
				ImGui::SameLine();
				if (ImGui::Selectable(std::filesystem::path(Path).stem().string().c_str(), bSelected, ImGuiSelectableFlags_None,
				                      ImVec2(0.0f, ItemThumbSize)))
				{
					Picked = MaterialFile::IsMaterialPath(Path) ? UAssetManager::Get().LoadMaterial(Path)
					                                            : UAssetManager::GetAssetByPath<UMaterial>(Path);
					bPicked = Picked != nullptr;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", Path.c_str());
				if (bSelected)
					ImGui::SetItemDefaultFocus();
				ImGui::PopID();
			}
			ImGui::EndChild();

			// 목록이 자식 창 안에 있어 Selectable이 콤보를 자동으로 닫지 않으므로 직접 닫는다.
			if (bPicked)
			{
				if (Picked != Current)
					Pick(Picked);
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndCombo();
		}
		ImGui::EndGroup();
		ImGui::PopID();
		return bChanged;
	}

	const char* GetSamplerComboName(ESamplerState State)
	{
		for (int i = 0; i < IM_ARRAYSIZE(SamplerComboValues); ++i)
			if (SamplerComboValues[i] == State)
				return SamplerComboNames[i];
		return "Custom";
	}

}
