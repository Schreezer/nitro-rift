#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "ApexSaveGame.generated.h"

/** Persistent player progress. Saved to slot "ApexProfile". */
UCLASS()
class NEONAPEX_API UApexSaveGame : public USaveGame
{
	GENERATED_BODY()
public:
	UPROPERTY() int32 Credits = 5000;
	UPROPERTY() TArray<FName> OwnedCars;
	UPROPERTY() FName SelectedCar = "sparrow";
	UPROPERTY() FLinearColor SelectedPaint = FLinearColor(1.0f, 0.75f, 0.05f);
	UPROPERTY() bool bCustomPaint = false;
	UPROPERTY() FName SelectedTrack = "neon_harbor";
	UPROPERTY() TMap<FName, float> BestLapByTrack;
	UPROPERTY() int32 RacesWon = 0;
	UPROPERTY() int32 TotalTakedowns = 0;
	UPROPERTY() float MasterVolume = 1.f;
};
