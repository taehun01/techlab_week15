#include "EnginePCH.h"
#include "Editor/Viewports/ViewportMath.h"
#include "Editor/Gizmo/GizmoRenderer.h"

#include "Render/GeometryGenerator.h"
#include "Camera/CameraComponent.h"
#include "Render/RenderCommand.h"
#include "Render/RenderResourceManager.h"
#include "Asset/AssetManager.h"

// Gizmo 축 렌더링의 초기 상태를 구성한다.
FGizmoRenderer::FGizmoRenderer()
{
}

// 축 Mesh·Shader·상수 버퍼와 축별 색상·회전을 준비한다.
bool FGizmoRenderer::Init(FRenderer* InRenderer)
{
	Renderer = InRenderer;

	LocationMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Arrow");
	RotationMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Ring");
	ScaleMesh = UAssetManager::GetAssetByPath<UStaticMesh>("ScaleBar");
	SphereMesh = UAssetManager::GetAssetByPath<UStaticMesh>("GizmoSphere");
	PlaneHandleMesh = UAssetManager::GetAssetByPath<UStaticMesh>("GizmoCube");

	CB = RenderCommand::CreateConstantBuffer(sizeof(FGizmoData));

	AxisDataArray.Add({FRotator(90.0f, 0.0f, 0.0f), FVector4(1.0f, 0.0f, 0.0f, 1.0f)});
	AxisDataArray.Add({FRotator(0.0f, 0.0f, -90.0f), FVector4(0.0f, 1.0f, 0.0f, 1.0f)});
	AxisDataArray.Add({FRotator(0.0f, 0.0f, 0.0f), FVector4(0.0f, 0.4f, 1.0f, 1.0f)});

	AxisDataArray.Add({FRotator(0.0f, 0.0f, 0.0f), FVector4(0.0f, 0.0f, 1.0f, 1.0f)});
	AxisDataArray.Add({FRotator(0.0f, 0.0f, 0.0f), FVector4(0.0f, 0.0f, 1.0f, 1.0f)});
	AxisDataArray.Add({FRotator(0.0f, 0.0f, 0.0f), FVector4(0.0f, 0.0f, 1.0f, 1.0f)});
	AxisDataArray.Add({FRotator(0.0f, 0.0f, 0.0f), FVector4(1.0f, 1.0f, 1.0f, 1.0f)}); // ScreenAxis

	Shader = FRenderResourceManager::GetShaderProgram("EngineResources/Shaders/GizmoShader.hlsl");

	PipelineState.Shader = Shader;
	PipelineState.Topology = EPrimitiveTopology::TriangleList;

	return false;
}

// 렌더 View의 카메라로 표시 위치를 구해 Gizmo Mesh를 그린다.
void FGizmoRenderer::OnRender(
    const FGizmo& Gizmo,
    const FMatrix& ViewProj,
    const FVector& CameraLocation,
    const bool bCameraOrthographic, float WorldScale, const FVector& CameraForward)
{
	if (!Gizmo.GetTarget())
		return;

	UStaticMesh* AxisMesh = nullptr;
	switch (Gizmo.GetMode())
	{
	case EGizmoMode::Location:
		AxisMesh = LocationMesh;
		break;
	case EGizmoMode::Rotation:
		AxisMesh = RotationMesh;
		break;
	case EGizmoMode::Scale:
		AxisMesh = ScaleMesh;
		break;
	case EGizmoMode::Select:
	default:
		return;
	}

	RenderCommand::BindPipelineState(PipelineState);

	const int HoveredAxis = Gizmo.GetHoveredAxis();

	const FVector GizmoLocation = Gizmo.GetRenderLocationForView(CameraLocation, bCameraOrthographic);
	FMatrix ScaleMatrix = FMatrix::Identity;
	ScaleMatrix.M[0][0] = ScaleMatrix.M[1][1] = ScaleMatrix.M[2][2] = WorldScale;
	DisplayScale = FMatrix::MakeTranslation(-GizmoLocation) * ScaleMatrix * FMatrix::MakeTranslation(GizmoLocation);
	// 축 3개
	RenderCommand::BindMesh(AxisMesh);
	Transform.Location = GizmoLocation;

	for (int i = 0; i < 3; ++i)
	{
		FMatrix World;

		if (Gizmo.GetMode() == EGizmoMode::Scale || Gizmo.GetSpace() == EGizmoSpace::Local)
		{
			FMatrix AxisRot = AxisDataArray[i].Rotator.Quaternion().ToFMatrix();
			FMatrix ObjRot = Gizmo.GetAxisRotation().Quaternion().ToFMatrix();
			FMatrix Trans = FMatrix::MakeTranslation(GizmoLocation);
			World = AxisRot * ObjRot * Trans;
		}
		else
		{
			Transform.Location = GizmoLocation;
			Transform.Rotation = AxisDataArray[i].Rotator.Quaternion();
			World = Transform.GetLocalMatrix();
		}

		FGizmoData Data{};
		Data.World = World;
		Data.ViewProj = ViewProj;
		Data.Color = (i == HoveredAxis)
		                 ? FVector4(1.0f, 1.0f, 0.0f, 1.0f) // hover 시 노랑
		                 : AxisDataArray[i].Color;

		DrawMesh(AxisMesh, Data);
	}

	if (Gizmo.GetMode() == EGizmoMode::Location && PlaneHandleMesh)
	{
		for (int Normal = 0; Normal < 3; ++Normal)
		{
			const FVector U = Gizmo.GetAxisDirection((Normal + 1) % 3);
			const FVector V = Gizmo.GetAxisDirection((Normal + 2) % 3);
			FMatrix World = FMatrix::Identity;
			for (int Axis = 0; Axis < 3; ++Axis)
			{
				const FVector Direction = Gizmo.GetAxisDirection(Axis) * (Axis == Normal ? 0.015f : 0.35f);
				World.M[Axis][0] = Direction.X;
				World.M[Axis][1] = Direction.Y;
				World.M[Axis][2] = Direction.Z;
			}
			const FVector Center = GizmoLocation + (U + V) * 0.475f;
			World.M[3][0] = Center.X;
			World.M[3][1] = Center.Y;
			World.M[3][2] = Center.Z;
			FGizmoData Data{};
			Data.World = World;
			Data.ViewProj = ViewProj;
			Data.Color = HoveredAxis == Normal + 3 ? FVector4(1, 1, 0, 1) : AxisDataArray[Normal].Color;
			DrawMesh(PlaneHandleMesh, Data);
		}
	}

	if (Gizmo.GetMode() != EGizmoMode::Rotation)
	{
		// 중앙 구
		Transform.Rotation = FQuat::Identity();

		FGizmoData SphereData{};
		SphereData.World = Transform.GetLocalMatrix();
		SphereData.ViewProj = ViewProj;
		SphereData.Color = (6 == HoveredAxis)
		                       ? FVector4(1.0f, 1.0f, 0.0f, 1.0f) // hover 시 노랑
		                       : AxisDataArray[6].Color;

		DrawMesh(SphereMesh, SphereData);
	}
	else
	{
		FVector Forward = bCameraOrthographic ? CameraForward : (GizmoLocation - CameraLocation).Normalized();
		FVector Right = EditorViewportMath::ScreenRight(Forward);
		FVector Up = Forward.Cross(Right);

		FMatrix Rot = FMatrix::Identity;
		Rot.M[0][0] = Right.X;
		Rot.M[0][1] = Right.Y;
		Rot.M[0][2] = Right.Z;
		Rot.M[1][0] = Up.X;
		Rot.M[1][1] = Up.Y;
		Rot.M[1][2] = Up.Z;
		Rot.M[2][0] = Forward.X;
		Rot.M[2][1] = Forward.Y;
		Rot.M[2][2] = Forward.Z;

		FMatrix Scale = FMatrix::Identity;
		Scale.M[0][0] = Scale.M[1][1] = Scale.M[2][2] = 1.3f;

		FMatrix Trans = FMatrix::MakeTranslation(GizmoLocation);

		FGizmoData Data{};
		Data.World = (Scale * Rot * Trans);
		Data.ViewProj = ViewProj;
		Data.Color = (6 == HoveredAxis)
		                 ? FVector4(1.0f, 1.0f, 0.0f, 1.0f) // hover 시 노랑
		                 : AxisDataArray[6].Color;

		DrawMesh(RotationMesh, Data);
	}
}

// 행렬·색상 상수를 바인딩해 지정 Gizmo Mesh를 그린다.
void FGizmoRenderer::DrawMesh(UStaticMesh* Mesh, const FGizmoData& Data)
{
	RenderCommand::BindMesh(Mesh);
	FGizmoData ScaledData = Data;
	ScaledData.World = Data.World * DisplayScale;
	RenderCommand::UpdateBufferData(CB.get(), &ScaledData, sizeof(FGizmoData));
	RenderCommand::BindConstantBuffer(0, CB.get(), EShaderBindFlagBits::Vertex);
	RenderCommand::DrawIndexed(Mesh->IndexBuffer->GetIndexCount());
}
