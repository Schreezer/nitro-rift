#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "ApexSaveGame.generated.h"

/** Persistent player progress. Saved to slot "ApexProfile" (test runs can pick another with -ApexSaveSlot=<name>). */
UCLASS()
class NEONAPEX_API UApexSaveGame : public USaveGame
{
	GENERATED_BODY()
public:
	/** 0/1: credits, cars, one paint. 2: paint per car, race setup, XP. Older saves are migrated on load (a v1 save
	 *  has no SaveVersion, so it loads as 0), then stamped with the current version. */
	UPROPERTY() int32 SaveVersion = 0;

	// v3. A completed event has bit 0 plus independently earned place/skill stars.
	UPROPERTY() TMap<FName, int32> EventStars;
	UPROPERTY() TMap<FName, int32> PartsByCar; // car id + part name -> tier 1..3
	UPROPERTY() int32 Credits = 5000;
	UPROPERTY() TArray<FName> OwnedCars;
	UPROPERTY() FName SelectedCar = "sparrow";
	/** v1 paint of the selected car (migrated into PaintByCar). */
	UPROPERTY() FLinearColor SelectedPaint = FLinearColor(1.0f, 0.75f, 0.05f);
	UPROPERTY() bool bCustomPaint = false;
	/** Paint chosen in the garage, per car id. Cars missing here use their catalog default. */
	UPROPERTY() TMap<FName, FLinearColor> PaintByCar;

	UPROPERTY() FName SelectedTrack = "neon_harbor";
	UPROPERTY() TMap<FName, float> BestLapByTrack;
	/** Race setup from the track screen: lap count per track (missing = the track default), rivals, traffic. */
	UPROPERTY() TMap<FName, int32> LapsByTrack;
	UPROPERTY() int32 NumOpponents = 7;
	UPROPERTY() bool bTraffic = true;

	UPROPERTY() int32 RacesPlayed = 0;
	UPROPERTY() int32 RacesWon = 0;
	UPROPERTY() int32 Podiums = 0;
	UPROPERTY() int32 TotalTakedowns = 0;
	UPROPERTY() int32 TotalXP = 0;
	UPROPERTY() float MasterVolume = 1.f;
	UPROPERTY() float MusicVolume = 0.8f;
	UPROPERTY() bool bRumble = true;
	UPROPERTY() bool bTiltSteering = false;
	UPROPERTY() int32 TiltSensitivity = 1;
};
