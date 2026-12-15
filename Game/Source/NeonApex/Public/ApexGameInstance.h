// Session state that survives map travel: garage selection, credits, last race result.
#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "ApexTypes.h"
#include "ApexGameInstance.generated.h"

class UApexSaveGame;

UCLASS()
class NEONAPEX_API UApexGameInstance : public UGameInstance
{
	GENERATED_BODY()
public:
	virtual void Init() override;

	static UApexGameInstance* Get(const UObject* WorldContext);

	// --- Garage selection ---
	UFUNCTION(BlueprintCallable) int32 GetSelectedCarIndex() const;
	UFUNCTION(BlueprintCallable) const FApexCarSpec& GetSelectedCar() const;
	UFUNCTION(BlueprintCallable) FLinearColor GetSelectedPaint() const;
	UFUNCTION(BlueprintCallable) void SelectCar(int32 CarIndex);          // only if owned
	UFUNCTION(BlueprintCallable) void SetPaint(const FLinearColor& Color);
	UFUNCTION(BlueprintCallable) bool IsCarOwned(int32 CarIndex) const;
	UFUNCTION(BlueprintCallable) bool BuyCar(int32 CarIndex);             // spends credits, selects, saves

	// --- Race setup ---
	UFUNCTION(BlueprintCallable) FName GetSelectedTrack() const;
	UFUNCTION(BlueprintCallable) void SelectTrack(FName TrackId);
	UPROPERTY(BlueprintReadWrite) int32 NumOpponents = 7;
	UPROPERTY(BlueprintReadWrite) int32 LapOverride = 0;                    // 0 = track default
	UPROPERTY(BlueprintReadWrite) bool bTrafficEnabled = true;
	int32 GetLapCount() const;

	/** Load the race map with the current selection. */
	UFUNCTION(BlueprintCallable) void StartRace();
	/** Back to the menu map. */
	UFUNCTION(BlueprintCallable) void ReturnToMenu();

	// --- Economy / results ---
	UFUNCTION(BlueprintCallable) int32 GetCredits() const;
	UFUNCTION(BlueprintCallable) void AddCredits(int32 Amount);
	/** Called by the race game mode when the player finishes. Awards credits and saves. */
	void SubmitRaceResult(const FApexRaceResult& Result);
	UPROPERTY(BlueprintReadOnly) FApexRaceResult LastResult;
	float GetBestLap(FName TrackId) const;

	UFUNCTION(BlueprintCallable) float GetMasterVolume() const;
	UFUNCTION(BlueprintCallable) void SetMasterVolume(float V);

	void SaveProgress();

private:
	UPROPERTY() TObjectPtr<UApexSaveGame> Save;
	void LoadOrCreate();
};
