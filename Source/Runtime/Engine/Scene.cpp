#include "EnginePCH.h"
#include "Scene.h"
#include "Landscape/LandscapeRender.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/AmbientLightComponent.h"

FScene::~FScene()
{
	LandscapeRender::ClearDebugOptions(this);
}

void FScene::AddPrimitive(UPrimitiveComponent* Component)
{
	if (!Component || Component->SceneProxy)
		return;

	FPrimitiveSceneProxy* Proxy = Component->CreateSceneProxy();
	if (!Proxy)
		return;
	Proxy->Scene = this;
	Proxy->PackedIndex = PrimitiveSceneProxies.Num();
	Component->SceneProxy = Proxy;
	MarkDirty(Proxy);
	MarkRenderStateDirty(Proxy);

	PrimitiveSceneProxies.Add(Proxy);
	PrimitiveBounds.Add(FAABB{});
	PrimitiveFlags.Add(0);

	bElementListChanged = true;
}

void FScene::RemovePrimitive(UPrimitiveComponent* Component)
{
	if (!Component || !Component->SceneProxy)
		return;

	FPrimitiveSceneProxy* Proxy = Component->SceneProxy;
	if (!Proxy)
		return;

	const uint32 Index = static_cast<uint32>(Proxy->PackedIndex);

	// 사라진 Caster의 그림자가 캐시에 남지 않도록 마지막 위치를 기록한다.
	if (Proxy->bCastsShadow)
		RecordShadowInvalidation(Proxy->GetBounds());

	PrimitiveSceneProxies.RemoveAtSwap(Index);
	PrimitiveBounds.RemoveAtSwap(Index);
	PrimitiveFlags.RemoveAtSwap(Index);

	if (Index < static_cast<uint32>(PrimitiveSceneProxies.Num()))
		PrimitiveSceneProxies[Index]->PackedIndex = static_cast<int32>(Index);

	if (Proxy->bQueuedForUpdate)
	{
		const int32 Found = DirtyProxies.Find(Proxy); // 프로젝트 TArray의 Find 이름에 맞게
		if (Found != INDEX_NONE)
			DirtyProxies.RemoveAtSwap(Found);
	}

	if (Proxy->bRenderStateQueued)
	{
		const int32 Found = RenderStateDirtyProxies.Find(Proxy);
		if (Found != INDEX_NONE)
			RenderStateDirtyProxies.RemoveAtSwap(Found);
	}

	Component->SceneProxy = nullptr;
	delete Proxy;

	bElementListChanged = true;
}

void FScene::RemoveAllPrimitives()
{
	// 하나씩 RemovePrimitive하면 대기열 검색(Find)이 물체 수만큼 반복되므로 통째로 비운다.
	for (FPrimitiveSceneProxy* Proxy : PrimitiveSceneProxies)
	{
		if (UPrimitiveComponent* Component = Proxy->GetComponent())
			Component->SceneProxy = nullptr;
		delete Proxy;
	}
	PrimitiveSceneProxies.Reset();
	PrimitiveBounds.Reset();
	PrimitiveFlags.Reset();
	DirtyProxies.Reset();
	RenderStateDirtyProxies.Reset();
	BVH.Clear();
	bElementListChanged = true;
	InvalidateAllShadows();
}

void FScene::AddLight(ULightComponent* Component)
{
	if (!Component || Component->SceneProxy)
		return;

	FLightSceneProxy* Proxy = Component->CreateSceneProxy();
	if (!Proxy)
	{
		if (UAmbientLightComponent* Ambient = Cast<UAmbientLightComponent>(Component))
			if (AmbientLights.Find(Ambient) == INDEX_NONE)
				AmbientLights.Add(Ambient);
		return;
	}

	Proxy->Scene = this;
	Component->SceneProxy = Proxy;

	if (Component->GetLightType() == ELightType::Directional)
	{
		Proxy->PackedIndex = DirectionalLightProxies.Num();
		DirectionalLightProxies.Add(static_cast<FDirectionalLightSceneProxy*>(Proxy));
	}
	else
	{
		Proxy->PackedIndex = LocalLightProxies.Num();
		LocalLightProxies.Add(static_cast<FLocalLightSceneProxy*>(Proxy));
	}

	// PackedIndex는 RemoveAtSwap 때마다 바뀌므로, Id는 Lights의 빈 칸을 재사용해 고정한다.
	FLightSceneInfo* Info = new FLightSceneInfo();
	Info->Proxy = Proxy;
	Info->Scene = this;
	Info->Id = Lights.Find(nullptr);
	if (Info->Id == INDEX_NONE)
	{
		Info->Id = Lights.Num();
		Lights.Add(Info);
	}
	else
	{
		Lights[Info->Id] = Info;
	}
	Proxy->LightSceneInfo = Info;
}

void FScene::RemoveLight(ULightComponent* Component)
{
	if (!Component)
		return;

	FLightSceneProxy* Proxy = Component->SceneProxy;
	if (!Proxy)
	{
		if (UAmbientLightComponent* Ambient = Cast<UAmbientLightComponent>(Component))
		{
			const int32 Found = AmbientLights.Find(Ambient);
			if (Found != INDEX_NONE)
				AmbientLights.RemoveAtSwap(Found);
		}
		return;
	}

	const int32 Index = Proxy->PackedIndex;
	if (Component->GetLightType() == ELightType::Directional)
	{
		DirectionalLightProxies.RemoveAtSwap(Index);
		if (Index < DirectionalLightProxies.Num())
			DirectionalLightProxies[Index]->PackedIndex = Index;
	}
	else
	{
		LocalLightProxies.RemoveAtSwap(Index);
		if (Index < LocalLightProxies.Num())
			LocalLightProxies[Index]->PackedIndex = Index;
	}

	if (FLightSceneInfo* Info = Proxy->LightSceneInfo)
	{
		if (Info->Id >= 0 && Info->Id < Lights.Num())
			Lights[Info->Id] = nullptr;
		delete Info;
	}

	Component->SceneProxy = nullptr;
	delete Proxy;
}

void FScene::RemoveAllLights()
{
	for (FLightSceneInfo* Info : Lights)
		delete Info;
	Lights.Reset();
	for (FLightSceneProxy* Proxy : DirectionalLightProxies)
		delete Proxy;
	for (FLightSceneProxy* Proxy : LocalLightProxies)
		delete Proxy;
	DirectionalLightProxies.Reset();
	LocalLightProxies.Reset();
	AmbientLights.Reset();
}

void FScene::AddDecal(UDecalComponent* Component)
{
	if (Component == nullptr)
		return;
	if (Decals.Find(Component) != INDEX_NONE)
		return;

	Decals.Push(Component);
}

void FScene::RemoveDecal(UDecalComponent* Component)
{
	const int32 idx = Decals.Find(Component);
	if (idx != INDEX_NONE)
		Decals.RemoveAtSwap(idx);
}

void FScene::RemoveAllDecals()
{
	Decals.Reset();
}

FAmbientLightRenderData FScene::GetAmbientLight(bool bGameView) const
{
	for (const UAmbientLightComponent* Ambient : AmbientLights)
	{
		if (!Ambient || !Ambient->IsShown(bGameView))
			continue;
		const FLinearColor Color(Ambient->GetLightColor());
		return {FVector4(Color.R, Color.G, Color.B, Ambient->GetIntensity())};
	}
	return {};
}

void FScene::UpdateAllTransforms()
{
	for (FPrimitiveSceneProxy* Proxy : RenderStateDirtyProxies)
	{
		// CastShadow·표시 여부·메시가 바뀌면 그림자 결과가 달라질 수 있다. 드물게 일어나므로 Caster 여부와 무관하게 기록한다.
		RecordShadowInvalidation(Proxy->GetBounds());
		Proxy->UpdateRenderState();
		PrimitiveFlags[Proxy->PackedIndex] = Proxy->IsVisible() ? 1 : 0;
		Proxy->bRenderStateQueued = false;
	}
	RenderStateDirtyProxies.Reset();

	for (FPrimitiveSceneProxy* Proxy : DirtyProxies)
	{
		const FAABB OldBounds = Proxy->GetBounds();
		Proxy->UpdateTransform();
		// 그림자가 사라진 자리(이전)와 새로 생긴 자리(이후)를 모두 지워야 한다.
		if (Proxy->bCastsShadow)
		{
			RecordShadowInvalidation(OldBounds);
			RecordShadowInvalidation(Proxy->GetBounds());
		}
		PrimitiveBounds[Proxy->PackedIndex] = Proxy->GetBounds();
		PrimitiveFlags[Proxy->PackedIndex] = Proxy->IsVisible() ? 1 : 0;
		Proxy->bQueuedForUpdate = false;
	}

	const bool bAnyMoved = DirtyProxies.Num() > 0;
	DirtyProxies.Reset();

	if (bElementListChanged)
	{
		BuildBVH();
		bElementListChanged = false;
	}
	else if (bAnyMoved)
	{
		BVH.Refit();
	}
}

void FScene::BuildBVH()
{
	BVH.Clear();
	// BillboardComponents.Reset();

	TArray<FPrimitiveSceneProxy*> Elements;
	Elements.Reserve(PrimitiveSceneProxies.Num());
	for (FPrimitiveSceneProxy* Proxy : PrimitiveSceneProxies)
	{
		if (Proxy && Proxy->GetComponent())
			Elements.Add(Proxy);
	}

	BVH.Build(std::span(Elements.GetData(), Elements.Num()));
}

void FScene::RecordShadowInvalidation(const FAABB& Bounds)
{
	if (ShadowInvalidations.Num() >= MaxShadowInvalidations)
	{
		// 오래된 절반을 버린다. 버린 기록을 아직 처리하지 않은 뷰는 OldestVersion을 보고 전부 다시 그린다.
		const int32 DropCount = ShadowInvalidations.Num() / 2;
		ShadowOldestVersion = ShadowInvalidations[DropCount - 1].Version;
		ShadowInvalidations.RemoveAt(0, DropCount);
	}
	ShadowInvalidations.Add({++ShadowVersion, Bounds});
}

void FScene::InvalidateAllShadows()
{
	ShadowInvalidations.Reset();
	ShadowOldestVersion = ++ShadowVersion;
}

void FScene::MarkDirty(FPrimitiveSceneProxy* Proxy)
{
	if (Proxy->bQueuedForUpdate)
		return; // 중복 추가 방지
	Proxy->bQueuedForUpdate = true;
	DirtyProxies.Add(Proxy);
}

void FScene::MarkRenderStateDirty(FPrimitiveSceneProxy* Proxy)
{
	if (!Proxy || Proxy->bRenderStateQueued)
		return;
	Proxy->bRenderStateQueued = true;
	RenderStateDirtyProxies.Add(Proxy);
}
