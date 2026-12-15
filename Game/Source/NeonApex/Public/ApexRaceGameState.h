// NEON APEX — replicated-style race snapshot read by the HUD (system 4: race).
// The race game mode writes this every tick; everything else only reads it.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameStateBase.h"
#include "ApexTypes.h"
#include "ApexRaceGameState.generated.h"

class AApexVehicle;

UCLASS()
class NEONAPEX_API AApexRaceGameState : public AGameStateBase
{
	GENERATED_BODY()
public:
	AApexRaceGameState();

	/** All racers, sorted by position (Standings[0] is the leader). Rewritten in place each tick. */
	UPROPERTY(BlueprintReadOnly, Category = "Race") TArray<FApexRacerStanding> Standings;

	UPROPERTY(BlueprintReadOnly, Category = "Race") EApexRacePhase Phase = EApexRacePhase::PreRace;
	/** Seconds since the green light (0 before GO). */
	UPROPERTY(BlueprintReadOnly, Category = "Race") float RaceTime = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Race") int32 TotalLaps = 3;
	/** cm along the main spline. */
	UPROPERTY(BlueprintReadOnly, Category = "Race") float LapLength = 0.f;

	/** Linear search (<= 8 racers). Null if the vehicle is not racing. */
	FApexRacerStanding* FindStanding(const AApexVehicle* Vehicle);
	const FApexRacerStanding* FindStanding(const AApexVehicle* Vehicle) const;

	/** The local player's standing, or null before the grid is spawned. */
	const FApexRacerStanding* GetPlayerStanding() const;

	int32 GetNumRacers() const { return Standings.Num(); }
};
