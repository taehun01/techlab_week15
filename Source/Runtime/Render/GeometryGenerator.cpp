#include "EnginePCH.h"
#include "GeometryGenerator.h"

namespace
{
	FBox CalculateAABB(const TArray<FVertex>& Vertices)
	{
		FBox Box;

		if (Vertices.Num() == 0)
		{
			Box.Min = {0.0f, 0.0f, 0.0f};
			Box.Max = {0.0f, 0.0f, 0.0f};

			return Box;
		}

		FVector Min{FLT_MAX, FLT_MAX, FLT_MAX};
		FVector Max{-FLT_MAX, -FLT_MAX, -FLT_MAX};
		for (const FVertex& Vertex : Vertices)
		{
			Min.X = fmin(Min.X, Vertex.Position.X);
			Min.Y = fmin(Min.Y, Vertex.Position.Y);
			Min.Z = fmin(Min.Z, Vertex.Position.Z);

			Max.X = fmax(Max.X, Vertex.Position.X);
			Max.Y = fmax(Max.Y, Vertex.Position.Y);
			Max.Z = fmax(Max.Z, Vertex.Position.Z);
		}
		Box.Min = Min;
		Box.Max = Max;

		return Box;
	}

	void CalculateNormals(TArray<FVertex>& Vertices, const TArray<uint32>& Indices)
	{
		for (FVertex& Vertex : Vertices)
		{
			Vertex.Normal = FVector();
		}
		for (int32 i = 0; i < Indices.Num(); i += 3)
		{
			uint32 IndexA = Indices[i];
			uint32 IndexB = Indices[i + 1];
			uint32 IndexC = Indices[i + 2];

			FVector A = Vertices[IndexA].Position;
			FVector B = Vertices[IndexB].Position;
			FVector C = Vertices[IndexC].Position;

			FVector Edge1 = B - A;
			FVector Edge2 = C - A;

			FVector Normal = FVector::Cross(Edge1, Edge2);

			Vertices[IndexA].Normal += Normal;
			Vertices[IndexB].Normal += Normal;
			Vertices[IndexC].Normal += Normal;
		}

		for (FVertex& Vertex : Vertices)
		{
			Vertex.Normal = Vertex.Normal.Normalized();
		}
	}
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreatePlane(float Size, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> PlaneMeshData = MakeUnique<FStaticMeshData>();

	float HalfSize = Size / 2.0f;

	TArray<FVector> positions =
	    {
	        FVector(-HalfSize, HalfSize, 0.0f),
	        FVector(HalfSize, HalfSize, 0.0f),
	        FVector(HalfSize, -HalfSize, 0.0f),
	        FVector(-HalfSize, -HalfSize, 0.0f),
	    };

	TArray<FVector2> uvs =
	    {
	        FVector2(0.0f, 0.0f),
	        FVector2(1.0f, 0.0f),
	        FVector2(1.0f, 1.0f),
	        FVector2(0.0f, 1.0f),
	    };

	for (int32 i = 0; i < positions.Num(); i++)
	{
		PlaneMeshData->Vertices.Add({positions[i], FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), uvs[i], Color});
	}

	PlaneMeshData->Indices.Add(0);
	PlaneMeshData->Indices.Add(2);
	PlaneMeshData->Indices.Add(1);

	PlaneMeshData->Indices.Add(0);
	PlaneMeshData->Indices.Add(3);
	PlaneMeshData->Indices.Add(2);

	CalculateNormals(PlaneMeshData->Vertices, PlaneMeshData->Indices);
	PlaneMeshData->AABB = CalculateAABB(PlaneMeshData->Vertices);

	return PlaneMeshData;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateCone(float Radius, float Height, int Segments, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> ConeMeshData = MakeUnique<FStaticMeshData>();

	TArray<FVertex>& Vertices = ConeMeshData->Vertices;
	TArray<uint32>& Indices = ConeMeshData->Indices;

	Vertices.Add({{0.0f, 0.0f, Height}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(0.5f, 0.0f), Color});

	float Slice = PI * 2.0f / Segments;

	for (int32 i = 0; i <= Segments; i++)
	{
		float angle = i * Slice;
		float x = -Radius * cosf(angle);
		float y = -Radius * sinf(angle);
		float u = (float)i / Segments;

		Vertices.Add({{x, y, 0.0f}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(u, 1.0f), Color});
	}

	for (int32 i = 0; i < Segments; i++)
	{
		uint32 bottomA = 1 + i;
		uint32 bottomB = 1 + i + 1;

		Indices.Add(0);
		Indices.Add(bottomA);
		Indices.Add(bottomB);
	}

	uint32 baseIndex = static_cast<uint32>(Vertices.Num());

	uint32 bottomCenterIdx = baseIndex;
	Vertices.Add({{0.0f, 0.0f, 0.0f}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(0.5f, 0.5f), Color});

	uint32 bottomRingStart = static_cast<uint32>(Vertices.Num());
	for (int32 i = 0; i <= Segments; i++)
	{
		float angle = i * Slice;
		float x = Radius * cosf(angle);
		float y = Radius * sinf(angle);
		float u = 0.5f + 0.5f * cosf(angle);
		float v = 0.5f + 0.5f * sinf(angle);

		Vertices.Add({{x, y, 0.0f}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(u, v), Color});
	}

	for (int32 i = 0; i < Segments; i++)
	{
		Indices.Add(bottomCenterIdx);
		Indices.Add(bottomRingStart + i + 1);
		Indices.Add(bottomRingStart + i);
	}

	CalculateNormals(ConeMeshData->Vertices, ConeMeshData->Indices);
	ConeMeshData->AABB = CalculateAABB(ConeMeshData->Vertices);

	return ConeMeshData;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateCylinder(float Radius, float Height, int32 Segments, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> CylinderMeshData = MakeUnique<FStaticMeshData>();

	TArray<FVertex>& Vertices = CylinderMeshData->Vertices;
	TArray<uint32>& Indices = CylinderMeshData->Indices;

	float Slice = PI * 2.0f / Segments;
	float HalfHeight = Height / 2.0f;

	for (int32 i = 0; i <= Segments; i++)
	{
		float angle = i * Slice;
		float x = Radius * cosf(angle);
		float y = Radius * sinf(angle);
		float u = (float)i / Segments;

		Vertices.Add({{x, y, -HalfHeight}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(u, 1.0f), Color});
		Vertices.Add({{x, y, HalfHeight}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(u, 0.0f), Color});
	}

	for (int32 i = 0; i < Segments; i++)
	{
		uint32 bottomA = i * 2;
		uint32 topA = i * 2 + 1;
		uint32 bottomB = (i + 1) * 2;
		uint32 topB = (i + 1) * 2 + 1;

		Indices.Add(bottomB);
		Indices.Add(topB);
		Indices.Add(topA);
		Indices.Add(bottomB);
		Indices.Add(topA);
		Indices.Add(bottomA);
	}

	uint32 baseIndex = static_cast<uint32>(Vertices.Num());

	uint32 bottomCenterIdx = baseIndex;
	Vertices.Add({{0.0f, 0.0f, -HalfHeight}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(0.5f, 0.5f), Color});

	uint32 topCenterIdx = baseIndex + 1;
	Vertices.Add({{0.0f, 0.0f, HalfHeight}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(0.5f, 0.5f), Color});

	uint32 bottomRingStart = static_cast<uint32>(Vertices.Num());
	for (int32 i = 0; i <= Segments; i++)
	{
		float angle = i * Slice;
		float x = Radius * cosf(angle);
		float y = Radius * sinf(angle);
		float u = 0.5f + 0.5f * cosf(angle);
		float v = 0.5f + 0.5f * sinf(angle);

		Vertices.Add({{x, y, -HalfHeight}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(u, v), Color});
	}

	uint32 topRingStart = static_cast<uint32>(Vertices.Num());
	for (int32 i = 0; i <= Segments; i++)
	{
		float angle = i * Slice;
		float x = Radius * cosf(angle);
		float y = Radius * sinf(angle);
		float u = 0.5f + 0.5f * cosf(angle);
		float v = 0.5f + 0.5f * sinf(angle);

		Vertices.Add({{x, y, HalfHeight}, FVector(0.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f), FVector2(u, v), Color});
	}

	for (int32 i = 0; i < Segments; i++)
	{
		Indices.Add(bottomCenterIdx);
		Indices.Add(bottomRingStart + i + 1);
		Indices.Add(bottomRingStart + i);
	}

	for (int32 i = 0; i < Segments; i++)
	{
		Indices.Add(topCenterIdx);
		Indices.Add(topRingStart + i);
		Indices.Add(topRingStart + i + 1);
	}

	CalculateNormals(CylinderMeshData->Vertices, CylinderMeshData->Indices);
	CylinderMeshData->AABB = CalculateAABB(CylinderMeshData->Vertices);

	return CylinderMeshData;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateArrow(float BodyRadius, float BodyHeight, float HeadRadius, float HeadHeight, int Segments, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> Arrow = CreateCylinder(BodyRadius, BodyHeight, Segments, Color);
	Arrow->Translate(FVector(0.0f, 0.0f, BodyHeight * 0.5f)); // 밑면을 0으로

	TUniquePtr<FStaticMeshData> Head = CreateCone(HeadRadius, HeadHeight, Segments, Color);
	Head->Translate(FVector(0.0f, 0.0f, BodyHeight));

	Arrow->Append(*Head);

	CalculateNormals(Arrow->Vertices, Arrow->Indices);
	Arrow->AABB = CalculateAABB(Arrow->Vertices);

	return Arrow;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateScaleBar(float BodyRadius, float BodyLength, float HeadSize, float Segments, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> Arrow = CreateCylinder(BodyRadius, BodyLength, static_cast<int32>(Segments), Color);
	Arrow->Translate(FVector(0.0f, 0.0f, BodyLength * 0.5f)); // 밑면을 0으로

	TUniquePtr<FStaticMeshData> Head = CreateCube(HeadSize, Color);
	Head->Translate(FVector(0.0f, 0.0f, BodyLength + HeadSize * 0.5f));

	Arrow->Append(*Head);

	CalculateNormals(Arrow->Vertices, Arrow->Indices);
	Arrow->AABB = CalculateAABB(Arrow->Vertices);

	return Arrow;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateRing(float Radius, float TubeRadius, int Segments, int TubeSegments, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> Data = MakeUnique<FStaticMeshData>();

	for (int i = 0; i <= Segments; ++i)
	{
		float theta = (float)i * 2.0f * PI / Segments; // 큰 원을 도는 각도
		float cosTheta = cosf(theta);
		float sinTheta = sinf(theta);
		float u = (float)i / Segments;

		for (int j = 0; j <= TubeSegments; ++j)
		{
			float phi = (float)j * 2.0f * PI / TubeSegments; // 단면 원을 도는 각도
			float cosPhi = cosf(phi);
			float sinPhi = sinf(phi);

			FVertex Vertex;
			Vertex.Position.X = (Radius + TubeRadius * cosPhi) * cosTheta;
			Vertex.Position.Y = (Radius + TubeRadius * cosPhi) * sinTheta;
			Vertex.Position.Z = TubeRadius * sinPhi;
			Vertex.UV = FVector2(u, (float)j / TubeSegments);
			Vertex.Color = Color;
			Data->Vertices.Add(Vertex);
		}
	}

	int stride = TubeSegments + 1;
	for (int i = 0; i < Segments; ++i)
	{
		for (int j = 0; j < TubeSegments; ++j)
		{
			int a = i * stride + j;
			int b = a + 1;
			int c = (i + 1) * stride + j;
			int d = c + 1;

			Data->Indices.Add(a);
			Data->Indices.Add(c);
			Data->Indices.Add(b);

			Data->Indices.Add(b);
			Data->Indices.Add(c);
			Data->Indices.Add(d);
		}
	}
	CalculateNormals(Data->Vertices, Data->Indices);
	Data->AABB = CalculateAABB(Data->Vertices);

	return Data;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateCube(float Size, const FVector4& Color)
{
	float HalfWidth = Size / 2.0f;
	float HalfHeight = Size / 2.0f;
	float HalfDepth = Size / 2.0f;

	TArray<FVector> positions =
	    {
	        // Front
	        FVector(-HalfWidth, -HalfHeight, -HalfDepth),
	        FVector(-HalfWidth, HalfHeight, -HalfDepth),
	        FVector(HalfWidth, HalfHeight, -HalfDepth),
	        FVector(HalfWidth, -HalfHeight, -HalfDepth),
	        // Back
	        FVector(-HalfWidth, -HalfHeight, HalfDepth),
	        FVector(-HalfWidth, HalfHeight, HalfDepth),
	        FVector(HalfWidth, HalfHeight, HalfDepth),
	        FVector(HalfWidth, -HalfHeight, HalfDepth)};

	TArray<FVector> colors =
	    {
	        FVector(1.0f, 0.0f, 0.6f), // Front
	        FVector(1.0f, 0.0f, 0.6f), // Back
	        FVector(0.6f, 1.0f, 0.0f), // Top
	        FVector(0.6f, 1.0f, 0.0f), // Bottom
	        FVector(0.0f, 0.6f, 1.0f), // Left
	        FVector(0.0f, 0.6f, 1.0f), // Right
	    };

	TArray<TArray<uint32>> cubeFaces =
	    {
	        {0, 1, 2, 3}, // Front
	        {7, 6, 5, 4}, // Back
	        {1, 5, 6, 2}, // Top
	        {4, 0, 3, 7}, // Bottom
	        {4, 5, 1, 0}, // Left
	        {3, 2, 6, 7}, // Right
	    };

	TArray<FVector2> faceUVs =
	    {
	        FVector2(0.0f, 1.0f),
	        FVector2(0.0f, 0.0f),
	        FVector2(1.0f, 0.0f),
	        FVector2(1.0f, 1.0f),
	    };

	TUniquePtr<FStaticMeshData> CubeMeshData = MakeUnique<FStaticMeshData>();

	for (int i = 0; i < 6; i++)
	{
		for (int j = 0; j < 4; j++)
		{
			FVertex Vertex;
			Vertex.Position = positions[cubeFaces[i][j]];
			Vertex.UV = faceUVs[j];
			Vertex.Color = FVector4(colors[i], 1.0f);
			CubeMeshData->Vertices.Add(Vertex);
		}

		uint32 BaseVertexIndex = i * 4;

		CubeMeshData->Indices.Add(BaseVertexIndex + 0);
		CubeMeshData->Indices.Add(BaseVertexIndex + 1);
		CubeMeshData->Indices.Add(BaseVertexIndex + 2);

		CubeMeshData->Indices.Add(BaseVertexIndex + 0);
		CubeMeshData->Indices.Add(BaseVertexIndex + 2);
		CubeMeshData->Indices.Add(BaseVertexIndex + 3);
	}

	CalculateNormals(CubeMeshData->Vertices, CubeMeshData->Indices);
	CubeMeshData->AABB = CalculateAABB(CubeMeshData->Vertices);

	return CubeMeshData;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateCapsule(float Radius, float HalfHeight, uint32 NumSlices, uint32 NumStacks, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> Mesh = MakeUnique<FStaticMeshData>();
	NumStacks = (NumStacks + 1) / 2 * 2;
	const float Cylinder = HalfHeight > Radius ? HalfHeight - Radius : 0.0f;
	const float SliceStep = PI * 2.0f / NumSlices;
	const float StackStep = PI / NumStacks;
	// 위 반구(적도 포함) → 아래 반구(적도 포함). 적도 고리가 두 번 들어가 그 사이가 원통 옆면이 된다.
	uint32 Rings = 0;
	for (uint32 i = 0; i <= NumStacks; ++i)
	{
		const uint32 Copies = i == NumStacks / 2 ? 2u : 1u;
		for (uint32 Copy = 0; Copy < Copies; ++Copy)
		{
			const float Phi = i * StackStep;
			const bool bUpper = i < NumStacks / 2 || (i == NumStacks / 2 && Copy == 0);
			const float z = Radius * cosf(Phi) + (bUpper ? Cylinder : -Cylinder);
			const float r = Radius * sinf(Phi);
			for (uint32 j = 0; j <= NumSlices; ++j)
			{
				const float Theta = j * SliceStep;
				FVertex Vertex;
				Vertex.Position = FVector(r * cosf(Theta), r * sinf(Theta), z);
				Vertex.UV = FVector2(float(j) / NumSlices, float(Rings) / (NumStacks + 1));
				Vertex.Color = Color;
				Mesh->Vertices.Add(Vertex);
			}
			++Rings;
		}
	}
	for (uint32 i = 0; i + 1 < Rings; ++i)
	{
		const uint32 Offset = (NumSlices + 1) * i;
		for (uint32 j = 0; j < NumSlices; ++j)
		{
			const uint32 TopL = Offset + j, TopR = Offset + j + 1;
			const uint32 BotL = Offset + NumSlices + 1 + j, BotR = Offset + NumSlices + 1 + j + 1;
			Mesh->Indices.Add(TopL);
			Mesh->Indices.Add(BotL);
			Mesh->Indices.Add(BotR);
			Mesh->Indices.Add(TopL);
			Mesh->Indices.Add(BotR);
			Mesh->Indices.Add(TopR);
		}
	}
	CalculateNormals(Mesh->Vertices, Mesh->Indices);
	Mesh->AABB = CalculateAABB(Mesh->Vertices);
	return Mesh;
}

TUniquePtr<FStaticMeshData> FGeometryGenerator::CreateSphere(float Radius, uint32 NumSlices, uint32 NumStacks, const FVector4& Color)
{
	TUniquePtr<FStaticMeshData> SphereMeshData = MakeUnique<FStaticMeshData>();

	const float SliceStep = PI * 2.0f / NumSlices;
	const float StackStep = PI / NumStacks;

	for (uint32 i = 0; i <= NumStacks; i++)
	{
		const float Phi = i * StackStep;
		const float z = Radius * cosf(Phi);
		const float r = Radius * sinf(Phi);

		for (uint32 j = 0; j <= NumSlices; j++)
		{
			const float Theta = j * SliceStep;

			FVertex Vertex;
			Vertex.Position = FVector(r * cosf(Theta), r * sinf(Theta), z);
			Vertex.UV = FVector2(float(j) / NumSlices, float(i) / NumStacks);
			Vertex.Color = Color;

			SphereMeshData->Vertices.Add(Vertex);
		}
	}

	for (uint32 i = 0; i < NumStacks; i++)
	{
		const uint32 offset = (NumSlices + 1) * i;
		for (uint32 j = 0; j < NumSlices; j++)
		{
			const uint32 TopL = offset + j;
			const uint32 TopR = offset + j + 1;
			const uint32 BotL = offset + NumSlices + 1 + j;
			const uint32 BotR = offset + NumSlices + 1 + j + 1;

			SphereMeshData->Indices.Add(TopL);
			SphereMeshData->Indices.Add(BotL);
			SphereMeshData->Indices.Add(BotR);

			SphereMeshData->Indices.Add(TopL);
			SphereMeshData->Indices.Add(BotR);
			SphereMeshData->Indices.Add(TopR);
		}
	}

	CalculateNormals(SphereMeshData->Vertices, SphereMeshData->Indices);
	SphereMeshData->AABB = CalculateAABB(SphereMeshData->Vertices);

	return SphereMeshData;
}

FStaticMeshData* FGeometryGenerator::GetMeshData(const FString& InName)
{
	TUniquePtr<FStaticMeshData>* MeshData = MeshDataMap.Find(InName);
	if (MeshData)
	{
		return (*MeshData).get();
	}
	return nullptr;
}

// 원형 창의 중심을 원점으로 하는 포탈 외장 메시와 머티리얼 슬롯을 만든다.
static TUniquePtr<FStaticMeshData> CreatePortalCabinet()
{
	auto Mesh = MakeUnique<FStaticMeshData>();
	const FVector4 White(1.0f, 1.0f, 1.0f, 1.0f);
	const auto Box = FGeometryGenerator::CreateCube(1.0f);
	const auto Disc = FGeometryGenerator::CreateCylinder(1.0f, 1.0f, 64, White);
	const auto Tube = FGeometryGenerator::CreateCylinder(1.0f, 1.0f, 12, White);
	constexpr float Opening = FGeometryGenerator::PortalOpeningRadius;

	// 이전 슬롯의 인덱스 범위를 닫고 새 머티리얼 섹션을 연다.
	auto BeginSection = [&](const char* Name, const FVector4& Color)
	{
		const uint32 Start = static_cast<uint32>(Mesh->Indices.Num());
		if (!Mesh->Sections.IsEmpty())
		{
			FStaticMeshSection& Previous = Mesh->Sections[Mesh->Sections.Num() - 1];
			Previous.IndexCount = Start - Previous.StartIndex;
		}
		const uint32 Slot = static_cast<uint32>(Mesh->MaterialSlots.Num());
		Mesh->MaterialSlots.Add({Name, Color});
		Mesh->Sections.Add({Start, 0, Slot});
	};

	// +X를 전면으로 삼아 부품을 배치하고 세워진 Frame의 로컬 좌표로 옮긴다.
	auto AddPart = [&](const FStaticMeshData& Part, const FVector& Center, const FVector& Size,
	                   float Pitch = 0.0f, float Yaw = 0.0f)
	{
		const int32 Start = Mesh->Vertices.Num();
		Mesh->Append(Part);
		const FMatrix Rotation = FRotator(Pitch, Yaw, 0.0f).Quaternion().ToFMatrix();
		for (int32 Index = Start; Index < Mesh->Vertices.Num(); ++Index)
		{
			FVertex& Vertex = Mesh->Vertices[Index];
			const FVector& Point = Vertex.Position;
			FVector Position = Center + Rotation.TransformVector(FVector(Point.X * Size.X, Point.Y * Size.Y, Point.Z * Size.Z));
			// 창 중심이 눈높이에 있어도 받침이 바닥에 닿도록 하단 외장을 늘린다.
			constexpr float CabinetBaseStart = -62.0f;
			if (Position.Z < CabinetBaseStart)
				Position.Z = CabinetBaseStart + (Position.Z - CabinetBaseStart) * (104.0f / 75.5f);
			Vertex.Position = FVector(-Position.Z, Position.Y, Position.X);
			Vertex.Color = White;
		}
	};

	// 두 지점을 잇는 손잡이와 전면 패널의 선을 그린다.
	auto AddBar = [&](const FVector& Start, const FVector& End, float Width, bool bRound)
	{
		const FVector Delta = End - Start;
		const float Horizontal = sqrtf(Delta.X * Delta.X + Delta.Y * Delta.Y);
		const float Pitch = FMath::RadiansToDegrees(atan2f(Horizontal, Delta.Z));
		const float Yaw = FMath::RadiansToDegrees(atan2f(Delta.Y, Delta.X));
		const float Length = Delta.Size();
		const float CrossSize = bRound ? Width * 0.5f : Width;
		AddPart(bRound ? *Tube : *Box, (Start + End) * 0.5f,
		        FVector(CrossSize, CrossSize, Length + (bRound ? Width * 0.35f : 0.0f)), Pitch, Yaw);
	};

	BeginSection("CoralEnamel", {0.67f, 0.084f, 0.047f, 1.0f});
	const auto Hood = FGeometryGenerator::CreateRing(Opening + 10.0f, 8.0f, 64, 16, White);
	const int32 HoodStart = Mesh->Vertices.Num();
	Mesh->Append(*Hood);
	for (int32 Index = HoodStart; Index < Mesh->Vertices.Num(); ++Index)
	{
		FVector& Point = Mesh->Vertices[Index].Position;
		// 후드 상단이 창 앞으로 더 길게 돌출되도록 단면 깊이를 바꾼다.
		const float HoodDepth = 2.0f - Point.X / 62.0f;
		Point.Z = Point.Z * HoodDepth - 8.0f;
	}
	AddPart(*Box, {-15, 0, -90}, {42, 86, 86});
	AddPart(*Box, {-14, 0, -132}, {55, 96, 11});
	AddPart(*Box, {5, 0, -64}, {23, 93, 29}, -25.0f);
	AddPart(*Disc, {52, 0, -133}, {61, 54, 8});

	BeginSection("AnodizedBezel", {0.22f, 0.38f, 0.41f, 1.0f});
	const auto Bezel = FGeometryGenerator::CreateRing(Opening + 3.5f, 3.5f, 64, 16, White);
	Mesh->Append(*Bezel);
	for (const float Side : {-1.0f, 1.0f})
		AddPart(*Tube, {9, Side * 38, -126}, {2, 2, 2}, 90.0f);

	BeginSection("Charcoal", {0.025f, 0.037f, 0.046f, 1.0f});
	AddPart(*Box, {16.2f, 0, -58.8f}, {2, 85, 21}, -25.0f);
	AddPart(*Disc, {54, 0, -128.5f}, {54, 47, 2});
	for (const float Side : {-1.0f, 1.0f})
	{
		const FVector Rail[] = {{-7, Side * 42, -64}, {3, Side * 58, -69}, {17, Side * 65, -77},
		                        {31, Side * 65, -90}, {46, Side * 63, -132}};
		for (int32 Index = 1; Index < ARRAYSIZE(Rail); ++Index)
			AddBar(Rail[Index - 1], Rail[Index], 6.0f, true);
		AddPart(*Box, {46, Side * 63, -134}, {13, 11, 6});
	}
	for (int32 Index = 0; Index < 6; ++Index)
		AddPart(*Box, {6.6f, -21, -103.0f - Index * 3.0f}, {1.5f, 25, 1.0f});

	BeginSection("TealServicePanel", {0.032f, 0.28f, 0.33f, 1.0f});
	AddPart(*Box, {7, 5, -86}, {3, 59, 13});
	AddPart(*Box, {17.8f, -15, -58.1f}, {2, 39, 10}, -25.0f);

	BeginSection("TealInlay", {0.095f, 0.49f, 0.47f, 1.0f});
	AddPart(*Box, {8.6f, -15, -87}, {0.8f, 11, 5});
	AddPart(*Box, {8.6f, 24, -86}, {0.8f, 9, 7});
	AddBar({8.6f, -10, -87}, {8.6f, 1, -87}, 0.9f, false);
	AddBar({8.6f, 1, -87}, {8.6f, 6, -84}, 0.9f, false);
	AddBar({8.6f, 6, -84}, {8.6f, 20, -84}, 0.9f, false);

	BeginSection("Signal", {1.6f, 0.60f, 0.075f, 1.0f});
	for (int32 Index = 0; Index < 3; ++Index)
		AddPart(*Box, {17.8f, 12.0f + Index * 7.0f, -58.1f}, {2.4f, 3.5f, 3.5f}, -25.0f);
	for (const float Side : {-1.0f, 1.0f})
	{
		const float Y = 19.0f * Side;
		AddBar({48, Y - 9, -127}, {65, Y, -127}, 2.4f, false);
		AddBar({65, Y, -127}, {48, Y + 9, -127}, 2.4f, false);
		AddPart(*Box, {77, Y, -127}, {4, 17, 2.0f});
	}

	FStaticMeshSection& Signal = Mesh->Sections[Mesh->Sections.Num() - 1];
	Signal.IndexCount = static_cast<uint32>(Mesh->Indices.Num()) - Signal.StartIndex;
	CalculateNormals(Mesh->Vertices, Mesh->Indices);
	Mesh->AABB = CalculateAABB(Mesh->Vertices);
	return Mesh;
}

namespace
{
// 고정 카메라의 외장과 렌즈를 슬롯별 머티리얼이 있는 한 개의 메시로 만든다.
TUniquePtr<FStaticMeshData> CreateFixedCameraStand()
{
	auto Mesh = MakeUnique<FStaticMeshData>();
	const FVector4 White(1.0f, 1.0f, 1.0f, 1.0f);
	const auto Box = FGeometryGenerator::CreateCube(1.0f);
	const auto Disc = FGeometryGenerator::CreateCylinder(1.0f, 1.0f, 48, White);
	const auto Bolt = FGeometryGenerator::CreateCylinder(1.0f, 1.0f, 6, White);
	const auto Glass = FGeometryGenerator::CreateSphere(1.0f, 32, 16, White);
	const auto Rim = FGeometryGenerator::CreateRing(10.2f, 0.42f, 48, 8, White);

	// 부품을 실측 크기로 바꾼 뒤 카메라의 로컬 좌표에 붙인다.
	auto AddPart = [&](const FStaticMeshData& Part, const FVector& Center, const FVector& Scale,
	                   const FRotator& Rotation = FRotator())
	{
		const int32 Start = Mesh->Vertices.Num();
		Mesh->Append(Part);
		const FMatrix Transform = Rotation.Quaternion().ToFMatrix();
		for (int32 Index = Start; Index < Mesh->Vertices.Num(); ++Index)
		{
			FVertex& Vertex = Mesh->Vertices[Index];
			const FVector Point = Vertex.Position;
			Vertex.Position = Center + Transform.TransformVector({Point.X * Scale.X, Point.Y * Scale.Y, Point.Z * Scale.Z});
			Vertex.Color = White;
		}
	};

	// XZ 윤곽에 두께를 주고 옆면의 모서리에서 면 노멀을 분리한다.
	auto AddShell = [&](const TArray<FVector2>& Outline, float CenterY, float Width)
	{
		const float Left = CenterY - Width * 0.5f;
		const float Right = CenterY + Width * 0.5f;
		for (const float Side : {-1.0f, 1.0f})
		{
			const uint32 Start = static_cast<uint32>(Mesh->Vertices.Num());
			for (const FVector2& Point : Outline)
				Mesh->Vertices.Add({{Point.X, CenterY + Side * Width * 0.5f, Point.Y}, {}, {}, Point * 0.01f, White});
			for (int32 Index = 1; Index + 1 < Outline.Num(); ++Index)
			{
				const uint32 Edge = Start + Index;
				Mesh->Indices.Add(Start);
				Mesh->Indices.Add(Side < 0.0f ? Edge : Edge + 1);
				Mesh->Indices.Add(Side < 0.0f ? Edge + 1 : Edge);
			}
		}
		for (int32 Index = 0; Index < Outline.Num(); ++Index)
		{
			const FVector2& A = Outline[Index];
			const FVector2& B = Outline[(Index + 1) % Outline.Num()];
			const uint32 Start = static_cast<uint32>(Mesh->Vertices.Num());
			Mesh->Vertices.Add({{A.X, Left, A.Y}, {}, {}, {0, 0}, White});
			Mesh->Vertices.Add({{A.X, Right, A.Y}, {}, {}, {0, 1}, White});
			Mesh->Vertices.Add({{B.X, Right, B.Y}, {}, {}, {1, 1}, White});
			Mesh->Vertices.Add({{B.X, Left, B.Y}, {}, {}, {1, 0}, White});
			for (uint32 Corner : {0u, 1u, 2u, 0u, 2u, 3u})
				Mesh->Indices.Add(Start + Corner);
		}
	};

	// 부품을 같은 색상끼리 묶어 한 머티리얼 섹션으로 그린다.
	auto BeginSection = [&](const char* Name, const FVector4& Color)
	{
		const uint32 Start = static_cast<uint32>(Mesh->Indices.Num());
		if (!Mesh->Sections.IsEmpty())
		{
			FStaticMeshSection& Previous = Mesh->Sections[Mesh->Sections.Num() - 1];
			Previous.IndexCount = Start - Previous.StartIndex;
		}
		const uint32 Slot = static_cast<uint32>(Mesh->MaterialSlots.Num());
		Mesh->MaterialSlots.Add({Name, Color});
		Mesh->Sections.Add({Start, 0, Slot});
	};

	const FRotator Forward(90.0f, 0.0f, 0.0f);
	const FRotator Sideways(0.0f, 0.0f, 90.0f);
	BeginSection("CoralEnamel", {0.76f, 0.095f, 0.065f, 1.0f});
	AddPart(*Disc, {0, 0, -12}, {6.8f, 6.8f, 130});
	AddPart(*Disc, {0, 0, -79}, {17, 15, 6});
	AddPart(*Disc, {0, 0, -74}, {9.5f, 9.5f, 5});
	for (const float Side : {-1.0f, 1.0f})
		AddShell({{-10, 42}, {5, 42}, {10, 49}, {10, 59}, {-12, 59}, {-12, 47}}, Side * 8.5f, 5.0f);
	AddShell({{-22, 60}, {-17, 55}, {11, 55}, {16, 59}, {16, 76}, {11, 82}, {-18, 82}, {-22, 78}}, 0, 42);

	BeginSection("OchreEnamel", {1.0f, 0.52f, 0.026f, 1.0f});
	AddShell({{-17, 81}, {10, 81}, {11, 85}, {6, 88}, {-15, 88}, {-18, 85}}, -3.0f, 13.0f);
	AddPart(*Disc, {-12, 11.0f, 82.7f}, {3, 3, 2.4f});

	BeginSection("Charcoal", {0.046f, 0.050f, 0.061f, 1.0f});
	for (const float Side : {-1.0f, 1.0f})
	{
		AddShell({{-24, 60}, {-19, 53}, {10, 53}, {17, 57}, {20, 64}, {20, 73}, {15, 80}, {-21, 85}, {-24, 82}}, Side * 23.0f, 4.5f);
		AddPart(*Box, {-17.5f, Side * 25.4f, 71}, {2, 0.8f, 11});
	}
	AddPart(*Disc, {18, 0, 68}, {11.8f, 11.8f, 5}, Forward);
	AddPart(*Disc, {22, 0, 68}, {10.7f, 10.7f, 3.6f}, Forward);
	AddPart(*Box, {-22.15f, 8.0f, 70}, {1.6f, 16.0f, 13.0f});
	AddPart(*Box, {-22.25f, -11, 72.5f}, {1.2f, 6, 4.5f});

	BeginSection("BrushedMetal", {0.41f, 0.45f, 0.48f, 1.0f});
	AddPart(*Rim, {23.9f, 0, 68}, {1, 1, 1}, Forward);
	for (const float Side : {-1.0f, 1.0f})
	{
		AddPart(*Bolt, {3, Side * 25.5f, 65}, {1.6f, 1.6f, 0.8f}, Sideways);
		AddPart(*Bolt, {-12, Side * 25.5f, 58}, {1.4f, 1.4f, 0.8f}, Sideways);
	}

	BeginSection("OpticalGlass", {0.036f, 0.14f, 0.22f, 1.0f});
	AddPart(*Glass, {22.8f, 0, 68}, {1.35f, 9.5f, 9.5f});
	AddPart(*Disc, {16.1f, -14, 69.5f}, {2.7f, 2.7f, 1.0f}, Forward);
	AddPart(*Box, {-23.0f, -11, 72.5f}, {0.4f, 4.5f, 3.1f});

	FStaticMeshSection& LastSection = Mesh->Sections[Mesh->Sections.Num() - 1];
	LastSection.IndexCount = static_cast<uint32>(Mesh->Indices.Num()) - LastSection.StartIndex;
	CalculateNormals(Mesh->Vertices, Mesh->Indices);
	Mesh->AABB = CalculateAABB(Mesh->Vertices);
	return Mesh;
}
}

void FGeometryGenerator::CreateDefaultMeshDatas()
{
	MeshDataMap["Cone"] = CreateCone(100.0f, 100.0f, 20, FVector4(1.0f, 1.0f, 1.0f, 1.0f));
	MeshDataMap["Cube"] = CreateCube(100.0f);
	MeshDataMap["GizmoCube"] = CreateCube(1.0f); // 기즈모는 화면 크기로 스케일하는 정규화 메시
	MeshDataMap["Cylinder"] = CreateCylinder(100.0f, 100.0f, 20, FVector4(1.0f, 1.0f, 1.0f, 1.0f));
	MeshDataMap["Sphere"] = CreateSphere(100.0f, 100, 50, FVector4(1.0f, 1.0f, 1.0f, 1.0f));
	// 반지름 50, 전체 높이 200 (충돌 캡슐을 그대로 맞출 수 있는 비율)
	MeshDataMap["Capsule"] = CreateCapsule(50.0f, 100.0f, 48, 24, FVector4(1.0f, 1.0f, 1.0f, 1.0f));
	MeshDataMap["Plane"] = CreatePlane(100.0f, FVector4(1.0f, 1.0f, 1.0f, 1.0f));
	MeshDataMap["Arrow"] = CreateArrow(0.1f, 1.0f, 0.2f, 0.5f, 20, FVector4(1.0f, 0.0f, 0.0f, 1.0f));
	MeshDataMap["Ring"] = CreateRing(1.0f, 0.03f, 32, 16, FVector4(1.0f, 0.0f, 0.0f, 1.0f));
	MeshDataMap["Torus"] = CreateRing(100.0f, 25.0f, 64, 24, FVector4(1.0f, 0.8f, 0.1f, 1.0f));
	MeshDataMap["PortalCabinet"] = CreatePortalCabinet();
	MeshDataMap["FixedCameraStand"] = CreateFixedCameraStand();
	MeshDataMap["ScaleBar"] = CreateScaleBar(0.1f, 1.0f, 0.4f, 20, FVector4(1.0f, 0.0f, 0.0f, 1.0f));
	MeshDataMap["GizmoSphere"] = CreateSphere(0.2f, 100, 50, FVector4(1.0f, 1.0f, 1.0f, 1.0f));
}
