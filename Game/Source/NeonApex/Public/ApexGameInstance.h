// Session state that survives map travel: garage selection, credits, XP, last race result.
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "ApexTypes.h"
#include "ApexCareer.h"
#include "ApexGameInstance.generated.h"

class FApexOnline;
class UApexSaveGame;
enum class EApexMenuScreen : uint8;

/** What the last race paid out, split up for the results screen (filled by SubmitRaceResult). */
struct FApexRaceRewards
{
	bool bValid = false;
	int32 PositionBonus = 0;
	int32 ScoreBonus = 0;
	int32 EventBonus = 0;
	int32 NewStars = 0;
	int32 GoalProgress = 0;
	FString Prize;
	bool bNotSaved = false;
	/** Credits paid for each driver level gained in the race (included in LastResult.CreditsEarned). */
	int32 LevelBonus = 0;
	int32 XPEarned = 0;
	int32 XPBefore = 0;
	int32 LevelBefore = 1;
	int32 LevelAfter = 1;
	bool bNewBestLap = false;
};

UCLASS()
class NEONAPEX_API UApexGameInstance : public UGameInstance
{
	GENERATED_BODY()
public:
	FApexOnline& Online() const { return *Session; }
	virtual void Init() override;
	virtual void Shutdown() override;

	static UApexGameInstance* Get(const UObject* WorldContext);

	// --- Garage selection ---
	UFUNCTION(BlueprintCallable) int32 GetSelectedCarIndex() const;
	UFUNCTION(BlueprintCallable) const FApexCarSpec& GetSelectedCar() const;
	UFUNCTION(BlueprintCallable) FLinearColor GetSelectedPaint() const;
	UFUNCTION(BlueprintCallable) void SelectCar(int32 CarIndex);          // only if owned
	/** Paint of the selected car. */
	UFUNCTION(BlueprintCallable) void SetPaint(const FLinearColor& Color);
	/** Paint saved for a car (its catalog default if none was chosen). */
	FLinearColor GetCarPaint(int32 CarIndex) const;
	/** Saves a paint for an owned car without selecting it. */
	void SetCarPaint(int32 CarIndex, const FLinearColor& Color);
	UFUNCTION(BlueprintCallable) bool IsCarOwned(int32 CarIndex) const;
	UFUNCTION(BlueprintCallable) bool BuyCar(int32 CarIndex);             // spends credits, selects, saves
	int32 GetNumOwnedCars() const;

	// --- Race setup ---
	UFUNCTION(BlueprintCallable) FName GetSelectedTrack() const;
	UFUNCTION(BlueprintCallable) void SelectTrack(FName TrackId);
	UPROPERTY(BlueprintReadWrite) int32 NumOpponents = 7;
	UPROPERTY(BlueprintReadWrite) int32 LapOverride = 0;                    // 0 = track default
	UPROPERTY(BlueprintReadWrite) bool bTrafficEnabled = true;
	int32 GetLapCount() const;
	/** Lap count last raced on a track from the menu (0 = its default). */
	int32 GetSavedLapOverride(FName TrackId) const;
	/** Stores the track screen's laps / rivals / traffic in the save (the menu calls this before StartRace; test
	 *  flags such as -ApexOpponents set the same fields but are never written to the save). */
	void CommitRaceSetup();

	/** Load the race map with the current selection. */
	UFUNCTION(BlueprintCallable) void StartRace();
	/** Back to the menu map. It opens on the garage when coming back from a race. */
	UFUNCTION(BlueprintCallable) void ReturnToMenu();
	/** NEXT RACE on the results screen: selects the next track, and the menu opens on the track screen this once. */
	void PrepareNextRace();
	/** Which tip the loading covers of this load show (the menu's and the race's are the same). */
	int32 GetLoadingTip() const { return GetRacesPlayed() + TimesBack; }
	/** Screen the menu should open on (consumed once by the menu game mode). Title on a fresh boot. */
	EApexMenuScreen ConsumeMenuEntryScreen();

	// --- Economy / results ---
	UFUNCTION(BlueprintCallable) int32 GetCredits() const;
	UFUNCTION(BlueprintCallable) void AddCredits(int32 Amount);
	/** Called by the race game mode when the player finishes. Awards credits + XP (level-ups pay a bonus) and saves. */
	void BeginOfflineRace() { bSettled = false; }
	void SubmitRaceResult(const FApexRaceResult& Result, int32 GoalProgress);
	int32 GetEventMask(int32 Index) const;
	int32 GetCampaignClears() const;
	int32 GetCampaignStars() const;
	bool ChooseEvent(int32 Index);
	int32 ActiveEvent() const { return RaceEvent; }
	int32 GetTier(int32 Car, ApexCareer::Part Part) const;
	FApexCarSpec TunedCar(int32 Car) const;
	/** One stock Sparrow for the shared online grid, the equipped car offline. */
	FApexCarSpec RaceCar() const;
	bool FitPart(int32 Car, ApexCareer::Part Part);
	bool IsProfileProtected() const { return bReadOnly; }
	FString SaveNotice() const;
	UPROPERTY(BlueprintReadOnly) FApexRaceResult LastResult;
	/** Breakdown of the last submitted result (credits, XP, levels). */
	const FApexRaceRewards& GetLastRewards() const { return LastRewards; }
	float GetBestLap(FName TrackId) const;

	// --- Driver level ---
	int32 GetTotalXP() const;
	int32 GetDriverLevel() const { return LevelForXP(GetTotalXP()); }
	int32 GetRacesPlayed() const;
	int32 GetRacesWon() const;
	int32 GetPodiums() const;
	static constexpr int32 MaxDriverLevel = 50;
	static int32 LevelForXP(int32 XP);
	/** Total XP needed to reach a level (level 1 = 0). */
	static int32 XPForLevel(int32 Level);
	/** 0..1 progress from the start of XP's level to the next one (1 at the cap). */
	static float LevelProgress01(int32 XP);
	/** XP a result is worth: score / 5 plus a placing bonus. */
	static int32 XPForResult(const FApexRaceResult& Result);
	/** Credits for reaching a level. */
	static int32 LevelUpBonus(int32 NewLevel) { return ApexCareer::LevelBonus(NewLevel); }
	/** Credits a finishing position pays before the score bonus. */
	static int32 PositionBonus(int32 Position);

	UFUNCTION(BlueprintCallable) float GetMasterVolume() const;
	UFUNCTION(BlueprintCallable) void SetMasterVolume(float V);
	/** Music level, 0..1, multiplied by the master volume. */
	UFUNCTION(BlueprintCallable) float GetMusicVolume() const;
	UFUNCTION(BlueprintCallable) void SetMusicVolume(float V);
	/** Gamepad vibration. */
	bool IsTiltSteering() const;
	int32 GetTiltSensitivity() const;
	void SetMobileSteering(bool bTilt, int32 Sensitivity);
	bool IsRumbleOn() const;
	void SetRumbleOn(bool bOn);

	bool SaveProgress();
	/** One-line summary of the save (credits, cars, selection, setup, XP) for test logs. */
	FString DescribeSave() const;

	// --- Test hooks ---
	/** -ApexFlowTest: the menus and the race script a full player session (see AApexMenuGameMode::TickFlowTest). */
	static bool IsFlowTest();
	/** Which menu visit of a -ApexFlowTest session this is (0 = boot, 1 = back from the race, ...). */
	int32 FlowMenuVisits = 0;

private:
	/** -ApexKeys=<file>: plays the game from a text file with real key, pad and mouse events (see ApexGameInstance.cpp). */
	bool TickKeyScript(float DeltaTime);
	bool TickPhoto(const TArray<FString>& Arg);
	TWeakObjectPtr<AActor> PhotoCamera, PhotoFrom;
	TArray<FString> KeyScript;
	int32 KeyScriptBurst = 0;
	int32 KeyScriptLine = 0;
	double KeyScriptNext = 0.0;
	double KeyScriptSince = 0.0;
	TArray<TPair<FName, double>> KeyScriptHeld;
	FTSTicker::FDelegateHandle KeyScriptHandle;

	UPROPERTY() TObjectPtr<UApexSaveGame> Save;
	void LoadOrCreate();
	void LoadProfile(const FString& Name, bool bFresh, int32 Grant);
	friend struct FApexCareerCheck;
	// Kept until a verified recovery copy is available, including on the first legacy migration.
	TArray<uint8> PendingBackup;
	FString SlotName;
	int32 RaceEvent = INDEX_NONE;
	bool bReturningToTour = false;
	bool bSettled = true;
	bool bReadOnly = false;
	bool bRecovered = false;
	bool bWriteFailed = false;
	FApexRaceRewards LastRewards;
	/** Set by ReturnToMenu, read by ConsumeMenuEntryScreen. */
	bool bReturningFromRace = false;
	bool bReturningFromOnline = false;
	TSharedPtr<FApexOnline> Session;
	bool bNextRace = false;
	int32 TimesBack = 0;
	/** Track of the last race this session (its assets are released when another one starts). */
	FName LastRacedTrack;
};
