// ACVCurveWallTool.h
// Generic spline-based wall tool, with towers (manual and automatic)
// and terrain adaptation via line trace.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Components/SplineComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Engine/EngineTypes.h"
#include "ACVCurveWallTool.generated.h"

UENUM(BlueprintType)
enum class ECVWallForwardAxis : uint8
{
	X UMETA(DisplayName = "X"),
	Y UMETA(DisplayName = "Y"),
	Z UMETA(DisplayName = "Z")
};

// ---------------------------------------------------------------------------------------------
// Terrain Snap
// ---------------------------------------------------------------------------------------------
USTRUCT(BlueprintType)
struct FCVTerrainSnapSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Terrain")
	bool bEnabled = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Terrain")
	TEnumAsByte<ECollisionChannel> TraceChannel = ECC_Visibility;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Terrain", meta = (ClampMin = "0.0"))
	float TraceUpDistance = 2000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Terrain", meta = (ClampMin = "0.0"))
	float TraceDownDistance = 2000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Terrain")
	float VerticalOffset = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Terrain")
	bool bTraceComplex = true;
};

// ---------------------------------------------------------------------------------------------
// Wall Body
// ---------------------------------------------------------------------------------------------
USTRUCT(BlueprintType)
struct FCVWallBodySettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body", meta = (ClampMin = "1.0"))
	float Height = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body", meta = (ClampMin = "1.0"))
	float Thickness = 100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body", meta = (ClampMin = "10.0"))
	float Resolution = 50.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body", meta = (ClampMin = "1.0"))
	float UVTileSize = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body")
	TObjectPtr<UMaterialInterface> Material = nullptr;
};

// ---------------------------------------------------------------------------------------------
// Mesh Layer
// ---------------------------------------------------------------------------------------------
USTRUCT(BlueprintType)
struct FCVWallMeshLayer
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	bool bEnabled = true;

	// Organization only
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	FName LayerName = "Base";

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	TObjectPtr<UStaticMesh> Mesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	ECVWallForwardAxis ForwardAxis = ECVWallForwardAxis::X;

	// Offset for the pieces
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	FVector LocalOffset = FVector::ZeroVector;

	//Strech and Snap
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	bool bStretchPiecesToFit = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	bool bFollowTerrain = true;

	//Mirror Options
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	bool bMirrorHorizontal = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	bool bMirrorVertical = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	bool bMirrorPositionAcrossSpline = false;

};


USTRUCT(BlueprintType)
struct FCVTowerPlacement
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	float Position = 0.f;

	// Tower Generation 
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	TObjectPtr<UStaticMesh> TowerMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	TSubclassOf<AActor> TowerActorClass;

	// Width (cm) the tower occupies on the curve - the wall is "cut" in this stretch, centered on Position
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower", meta = (ClampMin = "0.0"))
	float FootprintWidth = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	bool bAlignToSplineTangent = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	FRotator AdditionalRotation = FRotator::ZeroRotator;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	FVector Scale = FVector::OneVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	bool bSnapToTerrain = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	float VerticalOffset = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	FName TowerName = "Tower";
};

// ---------------------------------------------------------------------------------------------
// Tower Layer (Experimental)
// ---------------------------------------------------------------------------------------------
USTRUCT(BlueprintType)
struct FCVAutoTowerSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers")
	bool bEnabled = false;

	// Distance between towers (in meters)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers", meta = (ClampMin = "0.5", Units = "m"))
	float IntervalMeters = 20.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers")
	bool bEvenlySpace = true;

	// Places a tower at the start of the curve
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers")
	bool bPlaceAtStart = true;

	// Places a tower at the end of the curve 
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers")
	bool bPlaceAtEnd = true;

	// Skips the automatic tower if its space collides with a manual tower
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers")
	bool bSkipIfOverlapsManualTower = true;

	// Tower Template 
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Auto Towers")
	FCVTowerPlacement TowerTemplate;
};

// A stretch of the spline, as distances (cm) measured from its start
struct FSplineRange
{
	float Start = 0.f;
	float End = 0.f;

	FSplineRange() = default;
	FSplineRange(float InStart, float InEnd) : Start(InStart), End(InEnd) {}

	float Length() const { return End - Start; }
};

UCLASS()
class GOTHICKITBASH_API ACVCurveWallTool : public AActor
{
	GENERATED_BODY()

public:
	ACVCurveWallTool();

	//Tools Category
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Curve")
	TObjectPtr<USplineComponent> Spline;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body")
	FCVWallBodySettings WallBody;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Body")
	FCVTerrainSnapSettings TerrainSnap;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wall Layer")
	TArray<FCVWallMeshLayer> WallLayers;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	TArray<FCVTowerPlacement> Towers;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tower")
	FCVAutoTowerSettings AutoTowers;

	// Turn this off if you have a lot of geometry and want to edit the spline without freezing the editor;
	// in that case use the "Rebuild Wall" button manually.
	UPROPERTY(EditAnywhere, Category = "Build")
	bool bRebuildOnConstruction = true;

	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Build")
	void RebuildWall();

protected:
	virtual void OnConstruction(const FTransform& Transform) override;

private:
	// Other instances of this tool, ignored by the terrain line traces
	TArray<const AActor*> TraceIgnoredActors;

	void ClearGenerated();

	// Terrain and sampling
	bool TraceGroundZ(const FVector& WorldPoint, float& OutGroundZ) const;
	FVector SampleSplinePoint(float Distance, const FVector& Offset, bool bSnapToTerrain) const;

	// Towers
	TArray<FCVTowerPlacement> GatherAllTowers(float SplineLength) const;
	TArray<float> ComputeAutoTowerDistances(float SplineLength) const;
	void AppendAutoTowers(float SplineLength, TArray<FCVTowerPlacement>& InOutTowers) const;
	TArray<FSplineRange> ComputeFreeRanges(const TArray<FCVTowerPlacement>& AllTowers, float SplineLength) const;
	void SpawnTower(const FCVTowerPlacement& Tower, float SplineLength);

	// Wall (the body is one procedural mesh, the layers are spline mesh pieces)
	void BuildWallBody(const TArray<FSplineRange>& FreeRanges, float SplineLength);
	void BuildLayerAlongRange(const FCVWallMeshLayer& Layer, const FSplineRange& Range);

	static float GetTowerDistance(const FCVTowerPlacement& Tower, float SplineLength);
	static ESplineMeshAxis::Type ToSplineMeshAxis(ECVWallForwardAxis Axis);
};