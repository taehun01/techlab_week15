#include "EnginePCH.h"
#include "BoxComponent.h"
#include "Physics/Collision.h"
#include "Physics/BodySetup.h"
#include "Render/LineBatcher.h"

FVector UBoxComponent::GetScaledBoxExtent() const
{
	const FVector S = GetWorldScale3D().GetAbs(); // 음수 스케일(뒤집기)도 크기는 양수
	return FVector(BoxExtent.X * S.X, BoxExtent.Y * S.Y, BoxExtent.Z * S.Z);
}

FBox UBoxComponent::CalcLocalBounds() const
{
	if (!ConvexCollisionHulls.IsEmpty())
	{
		const FVector& First = ConvexCollisionHulls[0][0];
		FBox Bounds{First, First};
		for (const auto& Hull : ConvexCollisionHulls)
			for (const FVector& Point : Hull)
				Bounds.Expand({Point, Point});
		return Bounds;
	}
	return FBox{BoxExtent * -1.0f, BoxExtent};
}

bool UBoxComponent::PrepareConvexCollision(TArray<TArray<FVector>> Hulls, const FBodyInstance& Settings)
{
	if (IsRegistered() || Hulls.IsEmpty())
		return false;
	for (const auto& Hull : Hulls)
		if (Hull.Num() < 4)
			return false;
	ConvexCollisionHulls = std::move(Hulls);
	bUseDefaultCollision = false;
	BodyInstance.CopyBodyInstancePropertiesFrom(Settings);
	return BodyInstance.CollisionEnabled == ECollisionEnabled::NoCollision || PrepareDetachedPhysicsState();
}

void UBoxComponent::DrawDebug(FLineBatcher* LineBatcher, const FVector4& Color) const
{
	// 엔진에 이미 있는 함수. 로컬 박스의 8꼭짓점을 월드 행렬(회전·스케일 포함)로 옮겨 그린다
	LineBatcher->AddOrientedBox(FBox{BoxExtent * -1.0f, BoxExtent}, GetWorldMatrix(), Color);
}

void UBoxComponent::UpdateBodySetup(UBodySetup& Setup) const
{
	if (!ConvexCollisionHulls.IsEmpty())
	{
		const FVector Scale = GetWorldScale3D();
		for (const auto& Hull : ConvexCollisionHulls)
		{
			FKConvexElem& Elem = Setup.AggGeom.ConvexElems.Emplace_GetRef();
			for (const FVector& Point : Hull)
				Elem.VertexData.Add(Point * Scale);
		}
		return;
	}
	// FKBoxElem은 전체 길이를 쓴다.
	const FVector Extent = GetScaledBoxExtent();
	FKBoxElem Box;
	Box.X = std::max(Extent.X * 2.0f, 0.01f);
	Box.Y = std::max(Extent.Y * 2.0f, 0.01f);
	Box.Z = std::max(Extent.Z * 2.0f, 0.01f);
	Setup.AggGeom.BoxElems.Add(Box);
}
