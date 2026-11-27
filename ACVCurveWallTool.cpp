#include "ACVCurveWallTool.h"
#include "Components/ChildActorComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"

using namespace UE::Geometry;

namespace
{
	//One "rung" of a strip: two points (A and B) sharing a normal.
	//Every pair of neighbouring rungs becomes a quad.
	struct FStripRung
	{
		FVector A;
		FVector B;
		FVector Normal;
		FVector2D UVA;
		FVector2D UVB;

		FStripRung(const FVector& InA, const FVector& InB, const FVector& InNormal, const FVector2D& InUVA, const FVector2D& InUVB)
			: A(InA), B(InB), Normal(InNormal), UVA(InUVA), UVB(InUVB)
		{
		}
	};

	void AddStrip(FDynamicMesh3& Mesh, const TArray<FStripRung>& Rungs)
	{
		const int32 NumRungs = Rungs.Num();
		if (NumRungs < 2)
		{
			return;
		}

		FDynamicMeshUVOverlay* UVs = Mesh.Attributes()->PrimaryUV();
		FDynamicMeshNormalOverlay* Normals = Mesh.Attributes()->PrimaryNormals();

		const int32 FirstVertex = Mesh.VertexCount();

		for (int32 i = 0; i < NumRungs; ++i)
		{
			const FStripRung& Rung = Rungs[i];

			const auto AddVertex = [&](const FVector& Position, const FVector2D& UV)
				{
					//Each vertex gets its own UV and normal element, so the three indices always match
					const int32 VertexID = Mesh.AppendVertex(Position);
					const int32 UVElementID = UVs->AppendElement(FVector2f(static_cast<float>(UV.X), static_cast<float>(UV.Y)));
					const int32 NormalElementID = Normals->AppendElement(FVector3f(Rung.Normal));
					ensure(VertexID == UVElementID && VertexID == NormalElementID);
				};
			AddVertex(Rung.A, Rung.UVA);
			AddVertex(Rung.B, Rung.UVB);
		}

		const auto AddTriangle = [&](int32 V0, int32 V1, int32 V2)
			{
				const int32 TriangleID = Mesh.AppendTriangle(V0, V1, V2);
				if (TriangleID >= 0)
				{
					UVs->SetTriangle(TriangleID, FIndex3i(V0, V1, V2));
					Normals->SetTriangle(TriangleID, FIndex3i(V0, V1, V2));
				}
			};

		for (int32 i = 0; i < NumRungs - 1; ++i)
		{
			const int32 A0 = FirstVertex + i * 2;
			const int32 B0 = A0 + 1;
			const int32 A1 = FirstVertex + (i + 1) * 2;
			const int32 B1 = A1 + 1;

			const FVector QuadFacing = FVector::CrossProduct(
				Mesh.GetVertex(B0) - Mesh.GetVertex(A0),
				Mesh.GetVertex(B1) - Mesh.GetVertex(A0));
			const bool bReverseWinding = FVector::DotProduct(QuadFacing, Rungs[i].Normal) > 0.f;

			if (bReverseWinding)
			{
				AddTriangle(A0, B1, B0);
				AddTriangle(A0, A1, B1);
			}
			else
			{
				AddTriangle(A0, B0, B1);
				AddTriangle(A0, B1, A1);
			}
		}
	}

	//Length of the mesh along the axis that follows the curve, read from its bounds (cm)
	float GetMeshLengthAlongAxis(const UStaticMesh& Mesh, ECVWallForwardAxis Axis)
	{
		const FVector Size = Mesh.GetBounds().BoxExtent * 2.0;

		switch (Axis)
		{
		case ECVWallForwardAxis::Y: return static_cast<float>(Size.Y);
		case ECVWallForwardAxis::Z: return static_cast<float>(Size.Z);
		default:                    return static_cast<float>(Size.X);
		}
	}

	template <typename TComponent>
	void DestroyAllComponentsOfType(AActor* Owner)
	{
		TInlineComponentArray<TComponent*> Components;
		Owner->GetComponents(Components);
		for (TComponent* Component : Components)
		{
			if (Component)
			{
				Component->DestroyComponent();
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------------------------

ACVCurveWallTool::ACVCurveWallTool()
{
	PrimaryActorTick.bCanEverTick = false;

	Spline = CreateDefaultSubobject<USplineComponent>(TEXT("Spline"));
	SetRootComponent(Spline);
}

void ACVCurveWallTool::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	if (bRebuildOnConstruction)
	{
		RebuildWall();
	}
}

void ACVCurveWallTool::ClearGenerated()
{
	DestroyAllComponentsOfType<UStaticMeshComponent>(this);
	DestroyAllComponentsOfType<UChildActorComponent>(this);
	DestroyAllComponentsOfType<UDynamicMeshComponent>(this);
}

ESplineMeshAxis::Type ACVCurveWallTool::ToSplineMeshAxis(ECVWallForwardAxis Axis)
{
	switch (Axis)
	{
	case ECVWallForwardAxis::Y: return ESplineMeshAxis::Y;
	case ECVWallForwardAxis::Z: return ESplineMeshAxis::Z;
	default:                    return ESplineMeshAxis::X;
	}
}

float ACVCurveWallTool::GetTowerDistance(const FCVTowerPlacement& Tower, float SplineLength)
{
	return FMath::Clamp(Tower.Position, 0.f, SplineLength);
}

// ---------------------------------------------------------------------------------------------
// Terrain
// ---------------------------------------------------------------------------------------------

bool ACVCurveWallTool::TraceGroundZ(const FVector& WorldPoint, float& OutGroundZ) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	const FVector TraceStart = WorldPoint + FVector(0.f, 0.f, TerrainSnap.TraceUpDistance);
	const FVector TraceEnd = WorldPoint - FVector(0.f, 0.f, TerrainSnap.TraceDownDistance);

	FCollisionQueryParams Params(TEXT("CVWallTerrainTrace"), TerrainSnap.bTraceComplex, this);
	Params.AddIgnoredActors(TraceIgnoredActors);

	FHitResult Hit;
	if (!World->LineTraceSingleByChannel(Hit, TraceStart, TraceEnd, TerrainSnap.TraceChannel, Params))
	{
		return false;
	}

	OutGroundZ = Hit.ImpactPoint.Z;
	return true;
}

//Point on the spline at Distance, pushed by Offset (X = forward, Y = right, Z = up).
//With terrain snap, Offset.Z becomes the height above the ground that was hit.
FVector ACVCurveWallTool::SampleSplinePoint(float Distance, const FVector& Offset, bool bSnapToTerrain) const
{
	const FVector Location = Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::Local);
	const FVector Forward = Spline->GetDirectionAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::Local);
	const FVector Right = Spline->GetRightVectorAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::Local);
	const FVector Up = Spline->GetUpVectorAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::Local);

	const FVector OffsetPoint = Location + Forward * Offset.X + Right * Offset.Y;

	if (bSnapToTerrain && TerrainSnap.bEnabled)
	{
		const FTransform& SplineToWorld = Spline->GetComponentTransform();
		FVector WorldPoint = SplineToWorld.TransformPosition(OffsetPoint);

		float GroundZ = 0.f;
		if (TraceGroundZ(WorldPoint, GroundZ))
		{
			WorldPoint.Z = GroundZ + TerrainSnap.VerticalOffset + Offset.Z;
			return SplineToWorld.InverseTransformPosition(WorldPoint);
		}
	}

	return OffsetPoint + Up * Offset.Z;
}

// ---------------------------------------------------------------------------------------------
// Towers
// ---------------------------------------------------------------------------------------------

TArray<float> ACVCurveWallTool::ComputeAutoTowerDistances(float SplineLength) const
{
	TArray<float> Distances;

	const float Interval = AutoTowers.IntervalMeters * 100.f; // meters -> cm
	if (Interval <= KINDA_SMALL_NUMBER || SplineLength <= KINDA_SMALL_NUMBER)
	{
		return Distances;
	}

	const float Footprint = AutoTowers.TowerTemplate.FootprintWidth;
	if (Interval <= Footprint)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[CVCurveWallTool] %s: auto tower interval (%.0f cm) is <= tower footprint (%.0f cm); no wall will be generated between them."),
			*GetName(), Interval, Footprint);
	}

	const bool bClosed = Spline->IsClosedLoop();

	if (AutoTowers.bEvenlySpace)
	{
		const int32 NumSegments = FMath::Max(1, FMath::RoundToInt(SplineLength / Interval));
		const float Spacing = SplineLength / NumSegments;
		const int32 LastIndex = bClosed ? NumSegments - 1 : NumSegments;
		for (int32 i = 0; i <= LastIndex; ++i)
		{
			Distances.Add(i * Spacing);
		}
	}
	else
	{
		for (int32 i = 0; i * Interval <= SplineLength + KINDA_SMALL_NUMBER; ++i)
		{
			Distances.Add(FMath::Min(i * Interval, SplineLength));
		}
		if (bClosed && Distances.Num() > 1 && (SplineLength - Distances.Last()) < 1.f)
		{
			Distances.Pop();
		}
	}

	// Start / end
	if (!AutoTowers.bPlaceAtStart && !Distances.IsEmpty() && Distances[0] < 1.f)
	{
		Distances.RemoveAt(0);
	}

	if (!bClosed)
	{
		const bool bHasEndTower = !Distances.IsEmpty() && (SplineLength - Distances.Last()) < 1.f;

		if (bHasEndTower && !AutoTowers.bPlaceAtEnd)
		{
			Distances.Pop();
		}
		else if (!bHasEndTower && AutoTowers.bPlaceAtEnd)
		{
			//Exact interval mode: only adds the end tower if it fits without overlapping the last one
			const float LastDistance = Distances.IsEmpty() ? -UE_BIG_NUMBER : Distances.Last();
			if (SplineLength - LastDistance > Footprint)
			{
				Distances.Add(SplineLength);
			}
		}
	}

	return Distances;
}

void ACVCurveWallTool::AppendAutoTowers(float SplineLength, TArray<FCVTowerPlacement>& InOutTowers) const
{
	const float HalfFootprint = AutoTowers.TowerTemplate.FootprintWidth * 0.5f;

	const auto OverlapsManualTower = [&](float Distance)
		{
			return Towers.ContainsByPredicate([&](const FCVTowerPlacement& ManualTower)
				{
					const float ManualDistance = GetTowerDistance(ManualTower, SplineLength);
					return FMath::Abs(ManualDistance - Distance) < HalfFootprint + ManualTower.FootprintWidth * 0.5f;
				});
		};

	for (const float Distance : ComputeAutoTowerDistances(SplineLength))
	{
		if (AutoTowers.bSkipIfOverlapsManualTower && OverlapsManualTower(Distance))
		{
			continue;
		}

		FCVTowerPlacement Tower = AutoTowers.TowerTemplate;
		Tower.Position = Distance;
		InOutTowers.Add(Tower);
	}
}

TArray<FCVTowerPlacement> ACVCurveWallTool::GatherAllTowers(float SplineLength) const
{
	TArray<FCVTowerPlacement> AllTowers = Towers;
	if (AutoTowers.bEnabled)
	{
		AppendAutoTowers(SplineLength, AllTowers);
	}
	return AllTowers;
}

//Stretches of the spline NOT covered by any tower footprint (where the wall can exist)
TArray<FSplineRange> ACVCurveWallTool::ComputeFreeRanges(const TArray<FCVTowerPlacement>& AllTowers, float SplineLength) const
{
	TArray<FSplineRange> TowerRanges;
	TowerRanges.Reserve(AllTowers.Num());
	for (const FCVTowerPlacement& Tower : AllTowers)
	{
		const float Center = GetTowerDistance(Tower, SplineLength);
		const float HalfWidth = Tower.FootprintWidth * 0.5f;
		TowerRanges.Add(FSplineRange(
			FMath::Clamp(Center - HalfWidth, 0.f, SplineLength),
			FMath::Clamp(Center + HalfWidth, 0.f, SplineLength)));
	}

	TowerRanges.Sort([](const FSplineRange& A, const FSplineRange& B)
		{
			return A.Start < B.Start;
		});

	//Walk left to right: every gap between the furthest tower end so far and the next tower start is free.
	//Overlapping towers never open a gap, so they merge on their own.
	TArray<FSplineRange> FreeRanges;
	float Cursor = 0.f;
	for (const FSplineRange& TowerRange : TowerRanges)
	{
		if (TowerRange.Start > Cursor)
		{
			FreeRanges.Add(FSplineRange(Cursor, TowerRange.Start));
		}
		Cursor = FMath::Max(Cursor, TowerRange.End);
	}
	if (Cursor < SplineLength)
	{
		FreeRanges.Add(FSplineRange(Cursor, SplineLength));
	}

	return FreeRanges;
}

void ACVCurveWallTool::SpawnTower(const FCVTowerPlacement& Tower, float SplineLength)
{
	USceneComponent* TowerComponent = nullptr;

	if (Tower.TowerActorClass)
	{
		UChildActorComponent* ChildActorComponent = NewObject<UChildActorComponent>(this);
		ChildActorComponent->SetChildActorClass(Tower.TowerActorClass);
		TowerComponent = ChildActorComponent;
	}
	else if (Tower.TowerMesh)
	{
		UStaticMeshComponent* MeshComponent = NewObject<UStaticMeshComponent>(this);
		MeshComponent->SetStaticMesh(Tower.TowerMesh);
		TowerComponent = MeshComponent;
	}

	if (!TowerComponent)
	{
		return;
	}

	const float Distance = GetTowerDistance(Tower, SplineLength);

	FVector Location = Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
	FRotator Rotation = Tower.bAlignToSplineTangent
		? Spline->GetRotationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World)
		: FRotator::ZeroRotator;

	if (TerrainSnap.bEnabled && Tower.bSnapToTerrain)
	{
		float GroundZ = 0.f;
		if (TraceGroundZ(Location, GroundZ))
		{
			Location.Z = GroundZ;
		}
		Rotation = FRotator(0.f, Rotation.Yaw, 0.f);
	}
	Location.Z += Tower.VerticalOffset;

	Rotation = (Tower.AdditionalRotation.Quaternion() * Rotation.Quaternion()).Rotator();

	TowerComponent->AttachToComponent(Spline, FAttachmentTransformRules::KeepWorldTransform);
	TowerComponent->RegisterComponent();
	TowerComponent->SetWorldLocationAndRotation(Location, Rotation);
	TowerComponent->SetWorldScale3D(Tower.Scale);
}

// ---------------------------------------------------------------------------------------------
// Wall
// ---------------------------------------------------------------------------------------------

void ACVCurveWallTool::BuildLayerAlongRange(const FCVWallMeshLayer& Layer, const FSplineRange& Range)
{
	if (!Layer.Mesh)
	{
		return;
	}

	const float MeshLength = GetMeshLengthAlongAxis(*Layer.Mesh, Layer.ForwardAxis);
	if (MeshLength <= 1.f)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[CVCurveWallTool] %s: mesh '%s' has no length along its forward axis (%.2f cm); layer '%s' skipped. Check the ForwardAxis."),
			*GetName(), *Layer.Mesh->GetName(), MeshLength, *Layer.LayerName.ToString());
		return;
	}

	const float RangeLength = Range.Length();
	if (RangeLength <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	const int32 NumPieces = FMath::Max(1, FMath::RoundToInt(RangeLength / MeshLength));
	const float PieceLength = Layer.bStretchPiecesToFit ? (RangeLength / NumPieces) : MeshLength;
	const bool bSnap = TerrainSnap.bEnabled && Layer.bFollowTerrain;

	//Where the pieces are cut: piece i goes from CutDistances[i] to CutDistances[i + 1]
	TArray<float> CutDistances;
	CutDistances.Reserve(NumPieces + 1);
	for (int32 i = 0; i <= NumPieces; ++i)
	{
		const bool bIsLastCut = (i == NumPieces);
		const float Distance = (bIsLastCut && Layer.bStretchPiecesToFit) ? Range.End : Range.Start + PieceLength * i;
		CutDistances.Add(FMath::Min(Distance, Range.End));
	}

	TArray<FVector> CutPoints;
	CutPoints.Reserve(CutDistances.Num());
	for (const float Distance : CutDistances)
	{
		CutPoints.Add(SampleSplinePoint(Distance, Layer.LocalOffset, bSnap));
	}

	//Direction of the curve at each cut
	const auto GetDirectionAtCut = [&](int32 CutIndex) -> FVector
		{
			const FVector SplineDirection = Spline->GetDirectionAtDistanceAlongSpline(CutDistances[CutIndex], ESplineCoordinateSpace::Local);
			if (!bSnap)
			{
				return SplineDirection;
			}

			FVector FlatDirection(SplineDirection.X, SplineDirection.Y, 0.f);
			if (!FlatDirection.Normalize())
			{
				FlatDirection = SplineDirection;
			}

			//Keeps the spline's horizontal curvature, but the vertical slope comes from the terrain:
			const int32 PrevCut = FMath::Max(CutIndex - 1, 0);
			const int32 NextCut = FMath::Min(CutIndex + 1, CutPoints.Num() - 1);
			const FVector Delta = CutPoints[NextCut] - CutPoints[PrevCut];
			const float FlatDistance = FVector2D(Delta.X, Delta.Y).Size();
			const float Slope = FlatDistance > KINDA_SMALL_NUMBER ? Delta.Z / FlatDistance : 0.f;

			return (FlatDirection + FVector(0.f, 0.f, Slope)).GetSafeNormal();
		};

	TArray<FVector> CutDirections;
	CutDirections.Reserve(CutDistances.Num());
	for (int32 i = 0; i < CutDistances.Num(); ++i)
	{
		CutDirections.Add(GetDirectionAtCut(i));
	}

	const FVector2D MirrorScale(
		Layer.bMirrorHorizontal ? -1.f : 1.f,
		Layer.bMirrorVertical ? -1.f : 1.f);

	for (int32 i = 0; i < NumPieces; ++i)
	{
		const float PieceSpan = CutDistances[i + 1] - CutDistances[i];
		if (PieceSpan <= KINDA_SMALL_NUMBER)
		{
			continue;
		}

		USplineMeshComponent* PieceComponent = NewObject<USplineMeshComponent>(this);
		PieceComponent->SetMobility(EComponentMobility::Movable);
		PieceComponent->SetStaticMesh(Layer.Mesh);
		PieceComponent->SetForwardAxis(ToSplineMeshAxis(Layer.ForwardAxis));
		PieceComponent->SetStartScale(MirrorScale, false);
		PieceComponent->SetEndScale(MirrorScale, false);

		PieceComponent->AttachToComponent(Spline, FAttachmentTransformRules::KeepRelativeTransform);
		PieceComponent->RegisterComponent();

		// With terrain, the real piece length includes the climb/descent
		const float TangentLength = bSnap ? FVector::Dist(CutPoints[i], CutPoints[i + 1]) : PieceSpan;

		PieceComponent->SetStartAndEnd(
			CutPoints[i], CutDirections[i] * TangentLength,
			CutPoints[i + 1], CutDirections[i + 1] * TangentLength,
			true);
	}
}

void ACVCurveWallTool::BuildWallBody(const TArray<FSplineRange>& FreeRanges, float SplineLength)
{
	if (WallBody.Height <= 0.f || WallBody.Thickness <= 0.f)
	{
		return;
	}

	//One sample along the wall: top and bottom of the centre line, which way it faces, and how its sides are oriented.
	struct FBodySample
	{
		float Distance = 0.f;
		FVector Top = FVector::ZeroVector;
		FVector Base = FVector::ZeroVector;
		FVector Forward = FVector::ForwardVector;
		FVector Right = FVector::RightVector;
		FVector Tangent = FVector::ForwardVector;
	};

	const bool bSnap = TerrainSnap.bEnabled;
	const bool bClosed = Spline->IsClosedLoop();
	const FVector Up = FVector::UpVector;

	const float SectionSpacing = FMath::Max(WallBody.Resolution, 10.f);
	const float UVTileSize = FMath::Max(WallBody.UVTileSize, 1.f);
	const float Height = WallBody.Height;
	const float HalfThickness = WallBody.Thickness * 0.5f;
	const float VThickness = WallBody.Thickness / UVTileSize;

	//On closed curves the tile is adjusted to fit a whole number of times around the loop
	float UVTileAlong = UVTileSize;
	if (bClosed)
	{
		UVTileAlong = SplineLength / FMath::Max(1, FMath::RoundToInt(SplineLength / UVTileSize));
	}

	const auto GetLeftBase = [&](const FBodySample& Sample) { return Sample.Base - Sample.Right * HalfThickness; };
	const auto GetRightBase = [&](const FBodySample& Sample) { return Sample.Base + Sample.Right * HalfThickness; };
	const auto GetLeftTop = [&](const FBodySample& Sample) { return Sample.Top - Sample.Right * HalfThickness; };
	const auto GetRightTop = [&](const FBodySample& Sample) { return Sample.Top + Sample.Right * HalfThickness; };

	//Height of the wall at this sample (it varies when the bottom is snapped to the terrain)
	const auto GetVHeight = [&](const FBodySample& Sample) { return (Sample.Top.Z - Sample.Base.Z) / UVTileSize; };

	FDynamicMesh3 Mesh;
	Mesh.EnableAttributes();
	Mesh.Attributes()->SetNumUVLayers(1);
	Mesh.Attributes()->SetNumNormalLayers(1);

	for (const FSplineRange& Range : FreeRanges)
	{
		const float RangeLength = Range.Length();
		if (RangeLength <= KINDA_SMALL_NUMBER)
		{
			continue;
		}

		const int32 NumSections = FMath::Max(1, FMath::CeilToInt(RangeLength / SectionSpacing));

		TArray<FBodySample> Samples;
		Samples.Reserve(NumSections + 1);
		for (int32 i = 0; i <= NumSections; ++i)
		{
			FBodySample Sample;
			Sample.Distance = (i == NumSections) ? Range.End : Range.Start + RangeLength * (float(i) / NumSections);

			//The top stays at the spline height. With terrain snap, the bottom goes down to the ground
			const FVector SplinePoint = SampleSplinePoint(Sample.Distance, FVector::ZeroVector, false);
			Sample.Top = SplinePoint + Up * Height;
			Sample.Base = SplinePoint;
			if (bSnap)
			{
				const float GroundZ = SampleSplinePoint(Sample.Distance, FVector::ZeroVector, true).Z;
				Sample.Base.Z = FMath::Min(GroundZ, Sample.Top.Z);
			}

			const FVector SplineDirection = Spline->GetDirectionAtDistanceAlongSpline(Sample.Distance, ESplineCoordinateSpace::Local);
			Sample.Forward = FVector(SplineDirection.X, SplineDirection.Y, 0.f);
			if (!Sample.Forward.Normalize())
			{
				Sample.Forward = FVector::ForwardVector;
			}
			Sample.Right = FVector::CrossProduct(Up, Sample.Forward);

			Samples.Add(Sample);
		}

		for (int32 i = 0; i <= NumSections; ++i)
		{
			const FVector PathDirection = (Samples[FMath::Min(i + 1, NumSections)].Top - Samples[FMath::Max(i - 1, 0)].Top).GetSafeNormal();
			Samples[i].Tangent = PathDirection.IsNearlyZero() ? Samples[i].Forward : PathDirection;
		}

		//Side and top faces (U = absolute distance on the spline, so the texture is continuous between stretches)
		TArray<FStripRung> LeftFace, RightFace, TopFace;
		for (const FBodySample& Sample : Samples)
		{
			const FVector LeftBase = GetLeftBase(Sample);
			const FVector RightBase = GetRightBase(Sample);
			const FVector LeftTop = GetLeftTop(Sample);
			const FVector RightTop = GetRightTop(Sample);
			const float U = Sample.Distance / UVTileAlong;
			const float VHeight = GetVHeight(Sample);

			LeftFace.Add(FStripRung(LeftTop, LeftBase, -Sample.Right,
				FVector2D(-U, 0.f), FVector2D(-U, VHeight)));
			RightFace.Add(FStripRung(RightTop, RightBase, Sample.Right,
				FVector2D(U, 0.f), FVector2D(U, VHeight)));

			FVector TopNormal = FVector::CrossProduct(Sample.Tangent, Sample.Right).GetSafeNormal();
			if (TopNormal.Z < 0.f)
			{
				TopNormal = -TopNormal;
			}
			TopFace.Add(FStripRung(LeftTop, RightTop, TopNormal,
				FVector2D(U, 0.f), FVector2D(U, VThickness)));
		}

		AddStrip(Mesh, LeftFace);
		AddStrip(Mesh, RightFace);
		AddStrip(Mesh, TopFace);

		//End caps (not needed if the closed curve covers the whole loop)
		const bool bFullLoop = bClosed && Range.Start <= KINDA_SMALL_NUMBER && Range.End >= SplineLength - KINDA_SMALL_NUMBER;
		if (!bFullLoop)
		{
			const auto AddEndCap = [&](const FBodySample& Sample, const FVector& Normal)
				{
					const float VHeight = GetVHeight(Sample);

					TArray<FStripRung> Cap;
					Cap.Add(FStripRung(GetLeftTop(Sample), GetLeftBase(Sample), Normal,
						FVector2D(0.f, 0.f), FVector2D(0.f, VHeight)));
					Cap.Add(FStripRung(GetRightTop(Sample), GetRightBase(Sample), Normal,
						FVector2D(VThickness, 0.f), FVector2D(VThickness, VHeight)));
					AddStrip(Mesh, Cap);
				};

			AddEndCap(Samples[0], -Samples[0].Forward);
			AddEndCap(Samples.Last(), Samples.Last().Forward);
		}
	}

	if (Mesh.TriangleCount() == 0)
	{
		return;
	}

	//A single section for the whole wall
	UDynamicMeshComponent* BodyComponent = NewObject<UDynamicMeshComponent>(this);
	BodyComponent->SetMobility(EComponentMobility::Movable);
	BodyComponent->CollisionType = ECollisionTraceFlag::CTF_UseComplexAsSimple;
	BodyComponent->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
	BodyComponent->AttachToComponent(Spline, FAttachmentTransformRules::KeepRelativeTransform);
	BodyComponent->RegisterComponent();

	BodyComponent->SetMesh(MoveTemp(Mesh));

	if (WallBody.Material)
	{
		BodyComponent->SetMaterial(0, WallBody.Material);
	}
}

// ---------------------------------------------------------------------------------------------
// Rebuild
// ---------------------------------------------------------------------------------------------

void ACVCurveWallTool::RebuildWall()
{
	if (!Spline)
	{
		return;
	}

	ClearGenerated();

	const float SplineLength = Spline->GetSplineLength();
	if (SplineLength <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	//Other walls dont count as ground for the terrain traces
	TraceIgnoredActors.Reset();
	if (TerrainSnap.bEnabled)
	{
		if (UWorld* World = GetWorld())
		{
			for (TActorIterator<ACVCurveWallTool> It(World); It; ++It)
			{
				TraceIgnoredActors.Add(*It);
			}
		}
	}

	const TArray<FCVTowerPlacement> AllTowers = GatherAllTowers(SplineLength);
	const TArray<FSplineRange> FreeRanges = ComputeFreeRanges(AllTowers, SplineLength);

	BuildWallBody(FreeRanges, SplineLength);

	for (const FCVWallMeshLayer& Layer : WallLayers)
	{
		if (!Layer.bEnabled)
		{
			continue;
		}

		//The copy on the other side of the wall: the spline is the mirror plane, so only the sideways
		FCVWallMeshLayer MirroredLayer = Layer;
		MirroredLayer.LocalOffset.Y = -Layer.LocalOffset.Y;
		MirroredLayer.bMirrorHorizontal = !Layer.bMirrorHorizontal;

		for (const FSplineRange& Range : FreeRanges)
		{
			BuildLayerAlongRange(Layer, Range);

			if (Layer.bMirrorPositionAcrossSpline)
			{
				BuildLayerAlongRange(MirroredLayer, Range);
			}
		}
	}

	for (const FCVTowerPlacement& Tower : AllTowers)
	{
		SpawnTower(Tower, SplineLength);
	}
}