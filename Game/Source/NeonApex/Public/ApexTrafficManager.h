// NEON APEX — keeps a pool of civilian traffic flowing around the player (system 4: race).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexTrafficManager.generated.h"

class AApexTrafficCar;
class AApexTrack;

UCLASS()
class NEONAPEX_API AApexTrafficManager : public AActor
{
	GENERATED_BODY()
public:
	AApexTrafficManager();

	/** First traffic manager in the world (null if traffic is disabled). */
	static AApexTrafficManager* Get(const UObject* WorldContext);

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** The whole pool, active or parked. Check AApexTrafficCar::IsActiveTraffic(). */
	const TArray<TObjectPtr<AApexTrafficCar>>& GetCars() const { return Cars; }

	/** A smashed car finished tumbling: park it so it can be recycled ahead of the player. */
	void ReleaseCar(AApexTrafficCar* Car);

	/** True if no active, unsmashed car occupies Lane within [Distance - GapBehind, Distance + GapAhead]. */
	bool IsLaneClear(float Distance, float Lane, float GapAhead, float GapBehind, const AApexTrafficCar* Ignore) const;

	/** cm from Distance to the next stretch of road that belongs to a ramp: run-up, ramp, flight and landing. 0 = in one. */
	static float DistanceToRampZone(const AApexTrack& InTrack, float Distance);

	/** Master switch (e.g. for a photo/attract mode). Inactive = all cars parked. */
	void SetTrafficActive(bool bInActive);

	UPROPERTY(EditAnywhere, Category = "Traffic") int32 DesiredCount = 14;
	UPROPERTY(EditAnywhere, Category = "Traffic") int32 DesiredBehind = 3;
	UPROPERTY(EditAnywhere, Category = "Traffic") float SpawnAheadMin = 15000.f;   // 150 m
	UPROPERTY(EditAnywhere, Category = "Traffic") float SpawnAheadMax = 90000.f;   // 900 m
	UPROPERTY(EditAnywhere, Category = "Traffic") float SpawnBehindMin = 12000.f;
	UPROPERTY(EditAnywhere, Category = "Traffic") float SpawnBehindMax = 40000.f;
	UPROPERTY(EditAnywhere, Category = "Traffic") float RecycleBehind = 60000.f;   // 600 m
	UPROPERTY(EditAnywhere, Category = "Traffic") float RecycleAhead = 120000.f;
	/** Before the green light nothing spawns closer than this ahead of the grid. */
	UPROPERTY(EditAnywhere, Category = "Traffic") float PreRaceClearDistance = 60000.f;

private:
	bool PlaceCar(AApexTrafficCar* Car, float PlayerDist, bool bPreRace, int32 NumBehind);
	void UpdateFollowing(float DeltaSeconds);
	/** Is there still a way through for a racer near Distance if somebody (Ignore) drives in Lane there? At least two lanes side by
	 *  side have to stay open over 60 m of road, whoever cruises, changes lane or is spawned. */
	bool LeavesLine(float Distance, float Lane, const AApexTrafficCar* Ignore) const;
	/** Of a group that fills the road, the cars that have to fall back until there is a line again. */
	void OpenBlocks();
	int32 NearestLaneIndex(float Lateral) const;
	float Wrap(float D) const;
	float SignedWrap(float D) const;

	UPROPERTY() TArray<TObjectPtr<AApexTrafficCar>> Cars;
	UPROPERTY() TObjectPtr<AApexTrack> Track;

	TArray<float> Lanes;
	TSet<const AApexTrafficCar*> Yielding;     // dropping back to open the road
	float BlockTimer = 0.f;
	int32 NumBlocks = 0, NumLooks = 0;              // log
	float LapLength = 0.f;
	bool bTrafficActive = true;
	float LastPlayerDist = 0.f;
};
