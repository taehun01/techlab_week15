#include "EnginePCH.h"
#include "Render/Buffer.h"
#include "LandscapeComponentSceneProxy.h"
#include "LandscapeComponent.h"
#include "Render/RenderPacket.h"
#include "LandscapeProxy.h"
#include "Engine/Scene.h"
#include "UObject/Casts.h"
#include <cmath>
#include <queue>

TSharedPtr<const FLandscapeViewLODData> FLandscapeComponentSceneProxy::BuildViewLODs(const FScene& Scene, const FViewContext& View)
{
	auto Result = MakeShared<FLandscapeViewLODData>();
	struct FNode
	{
		const FPrimitiveSceneProxy* Proxy;
		const FLandscapeHeightmapResource* Heightmap;
		uint32 Layer;
		float LOD;
		bool bForced;
		int32 Neighbors[4]{-1, -1, -1, -1};
	};
	std::vector<FNode> Nodes;
	std::unordered_map<const FLandscapeHeightmapResource*, std::vector<int32>> Grids;
	for (const auto* Proxy : Scene.PrimitiveSceneProxies)
	{
		const auto* Component = Cast<ULandscapeComponent>(Proxy->GetComponent());
		if (!Component || !Component->GetSharedBuffers() || !Component->GetHeightmapResource() || !Proxy->GetRenderState())
			continue;
		const auto* Owner = Cast<ALandscapeProxy>(Component->GetOwner());
		const auto* Heightmap = Component->GetHeightmapResource().get();
		const auto& Bounds = Proxy->GetBounds();
		const float Radius = Bounds.Extent.Length();
		const float Distance = (Bounds.Center - View.CameraPosition).Length();
		const float ScreenSize = std::sqrt(std::max(View.ProjectionScaleSquared, 0.0f)) * Radius /
		                         (View.bOrthographic ? 1.0f : std::max(Distance, std::max(View.NearZ, 1.0f)));
		// A context without projection data (e.g. a standalone caller) uses LOD 0.
		const int32 Forced = Component->GetForcedLOD();
		const float LOD = LandscapeRender::SelectLOD(ScreenSize,
		    Component->GetSharedBuffers()->GetNumLODs(), View.ProjectionScaleSquared > 0 ? Forced : std::max(0, Forced),
		    Owner ? Owner->GetLOD0ScreenSize() : 0.5f, Owner ? Owner->GetLODDistribution() : 2.0f);
		const uint32 Layer = Heightmap->GetLayer(Component->GetSectionBaseX(), Component->GetSectionBaseY());
		auto& Grid = Grids[Heightmap];
		if (Grid.empty()) Grid.resize(Heightmap->GetComponentsX() * Heightmap->GetComponentsY(), -1);
		Grid[Layer] = int32(Nodes.size());
		Nodes.push_back({Proxy, Heightmap, Layer, LOD, Forced >= 0});
		Result->Identities[Proxy] = {Component->GetUUID(), Component->GetHeightmapResource(), Component->GetSharedBuffers()->GetConfig().GetKey()};
	}
	for (auto& Node : Nodes)
	{
		const auto& Grid = Grids[Node.Heightmap];
		const uint32 NX = Node.Heightmap->GetComponentsX(), NY = Node.Heightmap->GetComponentsY();
		const uint32 X = Node.Layer % NX, Y = Node.Layer / NX;
		if (X > 0) Node.Neighbors[0] = Grid[Node.Layer - 1];
		if (X + 1 < NX) Node.Neighbors[1] = Grid[Node.Layer + 1];
		if (Y > 0) Node.Neighbors[2] = Grid[Node.Layer - NX];
		if (Y + 1 < NY) Node.Neighbors[3] = Grid[Node.Layer + NX];
	}
	// Refine automatic neighbors until continuous LOD differences are <= 1.
	// Explicit forced LODs remain exact; edge collapse also supports larger gaps.
	using FPending = std::pair<float, int32>;
	std::priority_queue<FPending, std::vector<FPending>, std::greater<FPending>> Pending;
	for (int32 I = 0; I < int32(Nodes.size()); ++I) Pending.push({Nodes[I].LOD, I});
	while (!Pending.empty())
	{
		const auto [LOD, I] = Pending.top(); Pending.pop();
		if (LOD > Nodes[I].LOD) continue;
		for (int32 Neighbor : Nodes[I].Neighbors)
			if (Neighbor >= 0 && !Nodes[Neighbor].bForced && Nodes[Neighbor].LOD > LOD + 1.0f)
			{
				Nodes[Neighbor].LOD = LOD + 1.0f;
				Pending.push({LOD + 1.0f, Neighbor});
			}
	}
	for (const auto& Node : Nodes)
	{
		auto& Params = Result->Components[Node.Proxy];
		Params.LOD = Node.LOD;
		for (int32 Edge = 0; Edge < 4; ++Edge)
			Params.NeighborLODs[Edge] = Node.Neighbors[Edge] < 0 ? Node.LOD : Nodes[Node.Neighbors[Edge]].LOD;
	}
	return Result;
}

FLandscapeComponentSceneProxy::FLandscapeComponentSceneProxy(ULandscapeComponent* Component)
    : FPrimitiveSceneProxy(Component)
{
}

void FLandscapeComponentSceneProxy::UpdateRenderState()
{
	UpdateCommonFlags();
	RenderState.reset();
	bReady = false;
	auto* Component = static_cast<ULandscapeComponent*>(GetComponent());
	UMaterial* Material = Component->GetMaterial(0);
	VertexFactories.Reset();
	ForcedLOD = Component->GetForcedLOD();
	SplatResources = Component->GetSplatResources();
	if (!Material || !Component->GetSharedBuffers())
		return;
	for (int32 LOD = 0; LOD < Component->GetSharedBuffers()->GetNumLODs(); ++LOD)
	{
		auto Factory = MakeUnique<FLandscapeVertexFactory>();
		if (!Factory->Init(Component->GetSharedBuffers(), Component->GetHeightmapResource(),
		                   Component->GetSectionBaseX(), Component->GetSectionBaseY(), LOD))
			return;
		VertexFactories.Add(std::move(Factory));
	}

	auto State = MakeShared<FMeshRenderState>();
	State->Sections.Add({Material, 0, Component->GetSharedBuffers()->GetIndexBuffer()->GetIndexCount()});
	RenderState = std::move(State);
	bReady = true;
}

void FLandscapeComponentSceneProxy::GetDynamicMeshElements(FRenderQueue& Queue, const FViewContext& View)
{
	if (!bReady || !RenderState)
		return;
	FRenderPacket& Packet = Queue.AddDefaulted_GetRef();
	Packet.Proxy = this;
	const FVector Delta = GetBounds().Center - View.CameraPosition;
	if (View.LandscapeLODs)
	{
		const auto It = View.LandscapeLODs->Components.find(this);
		if (It != View.LandscapeLODs->Components.end()) Packet.LandscapeLODParams = It->second;
	}
	else
	{
		Packet.LandscapeLODParams.LOD = LandscapeRender::SelectLOD(1.0f, VertexFactories.Num(), ForcedLOD);
		for (float& Neighbor : Packet.LandscapeLODParams.NeighborLODs) Neighbor = Packet.LandscapeLODParams.LOD;
	}
	const int32 LOD = int32(Packet.LandscapeLODParams.LOD);
	Packet.VertexFactory = VertexFactories[LOD].get();
	Packet.LandscapeLOD = LOD;
	Packet.Material = GetSection(0).Material;
	Packet.LandscapeSplat = SplatResources.get();
	Packet.IndexCount = Packet.VertexFactory->GetIndexBuffer()->GetIndexCount();
	Packet.CameraToParticleDistance = Delta.Dot(Delta);
}
