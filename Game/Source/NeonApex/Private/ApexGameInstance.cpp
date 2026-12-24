#include "ApexGameInstance.h"
#include "ApexSaveGame.h"
#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexMenuWidgets.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	const TCHAR* GApexDefaultSlot = TEXT("ApexProfile");
	constexpr int32 GApexSaveVersion = 2;
}

bool UApexGameInstance::IsFlowTest()
{
	static const bool bFlow = FParse::Param(FCommandLine::Get(), TEXT("ApexFlowTest"));
	return bFlow;
}

void UApexGameInstance::Init()
{
	Super::Init();
	LoadOrCreate();
}

UApexGameInstance* UApexGameInstance::Get(const UObject* WorldContext)
{
	return WorldContext ? Cast<UApexGameInstance>(UGameplayStatics::GetGameInstance(WorldContext)) : nullptr;
}

void UApexGameInstance::LoadOrCreate()
{
	// Test runs can keep their own profile (-ApexSaveSlot=<name>) and start it from scratch (-ApexFreshSave), so
	// scripted runs neither depend on nor change the player's real progress.
	const TCHAR* Cmd = FCommandLine::Get();
	SlotName = GApexDefaultSlot;
	FString SlotArg;
	if (FParse::Value(Cmd, TEXT("ApexSaveSlot="), SlotArg) && !SlotArg.IsEmpty())
	{
		SlotName = SlotArg;
	}
	const bool bFresh = FParse::Param(Cmd, TEXT("ApexFreshSave"));
	if (bFresh && UGameplayStatics::DoesSaveGameExist(SlotName, 0))
	{
		UGameplayStatics::DeleteGameInSlot(SlotName, 0);
	}

	bool bLoaded = false;
	if (UGameplayStatics::DoesSaveGameExist(SlotName, 0))
	{
		Save = Cast<UApexSaveGame>(UGameplayStatics::LoadGameFromSlot(SlotName, 0));
		bLoaded = Save != nullptr;
	}
	if (!Save)
	{
		Save = Cast<UApexSaveGame>(UGameplayStatics::CreateSaveGameObject(UApexSaveGame::StaticClass()));
		Save->SaveVersion = GApexSaveVersion;
	}

	// v1 -> v2: the one custom paint belongs to the car that was selected.
	if (Save->SaveVersion < 2)
	{
		if (Save->bCustomPaint && !Save->PaintByCar.Contains(Save->SelectedCar))
		{
			Save->PaintByCar.Add(Save->SelectedCar, Save->SelectedPaint);
		}
		Save->SaveVersion = GApexSaveVersion;
	}

	// Starter cars are always owned.
	for (const FApexCarSpec& Car : ApexCatalog::GetCars())
	{
		if (Car.Price <= 0)
		{
			Save->OwnedCars.AddUnique(Car.Id);
		}
	}
	// Drop ids that are no longer in the catalog (renamed cars) so the owned count stays right.
	Save->OwnedCars.RemoveAll([](const FName& Id) { return ApexCatalog::FindCarIndex(Id) == INDEX_NONE; });
	if (ApexCatalog::FindCarIndex(Save->SelectedCar) == INDEX_NONE || !Save->OwnedCars.Contains(Save->SelectedCar))
	{
		Save->SelectedCar = ApexCatalog::GetCars()[0].Id;
	}

	// Test runs: -ApexGrantCredits=<n> adds credits once at boot (to try a purchase in a scripted run).
	int32 Grant = 0;
	if (FParse::Value(Cmd, TEXT("ApexGrantCredits="), Grant) && Grant > 0)
	{
		Save->Credits += Grant;
		UE_LOG(LogApex, Display, TEXT("ApexSave: -ApexGrantCredits added %d"), Grant);
	}

	// Race setup from the last menu race.
	NumOpponents = FMath::Clamp(Save->NumOpponents, 0, 7);
	bTrafficEnabled = Save->bTraffic;
	LapOverride = GetSavedLapOverride(GetSelectedTrack());

	UE_LOG(LogApex, Display, TEXT("ApexSave: %s slot '%s' %s"), bLoaded ? TEXT("loaded") : TEXT("created"), *SlotName, *DescribeSave());
}

FString UApexGameInstance::DescribeSave() const
{
	if (!Save)
	{
		return TEXT("(no save)");
	}
	FString Owned;
	for (const FName& Id : Save->OwnedCars)
	{
		Owned += (Owned.IsEmpty() ? TEXT("") : TEXT(",")) + Id.ToString();
	}
	FString Paints;
	for (const TPair<FName, FLinearColor>& P : Save->PaintByCar)
	{
		Paints += FString::Printf(TEXT("%s%s=%s"), Paints.IsEmpty() ? TEXT("") : TEXT(","), *P.Key.ToString(), *P.Value.ToFColor(true).ToHex());
	}
	return FString::Printf(TEXT("credits=%d owned=[%s] car=%s paints=[%s] track=%s laps=%d opponents=%d traffic=%d xp=%d level=%d races=%d wins=%d podiums=%d takedowns=%d"),
		Save->Credits, *Owned, *Save->SelectedCar.ToString(), *Paints, *Save->SelectedTrack.ToString(), GetLapCount(), NumOpponents,
		bTrafficEnabled ? 1 : 0, Save->TotalXP, LevelForXP(Save->TotalXP), Save->RacesPlayed, Save->RacesWon, Save->Podiums, Save->TotalTakedowns);
}

void UApexGameInstance::SaveProgress()
{
	if (Save)
	{
		Save->SaveVersion = GApexSaveVersion;
		if (!UGameplayStatics::SaveGameToSlot(Save, SlotName, 0))
		{
			UE_LOG(LogApex, Warning, TEXT("ApexSave: could not write slot '%s'"), *SlotName);
		}
	}
}

int32 UApexGameInstance::GetSelectedCarIndex() const
{
	const int32 Index = Save ? ApexCatalog::FindCarIndex(Save->SelectedCar) : 0;
	return Index == INDEX_NONE ? 0 : Index;
}

const FApexCarSpec& UApexGameInstance::GetSelectedCar() const
{
	return ApexCatalog::GetCar(GetSelectedCarIndex());
}

FLinearColor UApexGameInstance::GetSelectedPaint() const
{
	return GetCarPaint(GetSelectedCarIndex());
}

FLinearColor UApexGameInstance::GetCarPaint(int32 CarIndex) const
{
	const FApexCarSpec& Car = ApexCatalog::GetCar(CarIndex);
	if (const FLinearColor* Paint = Save ? Save->PaintByCar.Find(Car.Id) : nullptr)
	{
		return *Paint;
	}
	return Car.DefaultPaint;
}

void UApexGameInstance::SelectCar(int32 CarIndex)
{
	if (Save && IsCarOwned(CarIndex))
	{
		Save->SelectedCar = ApexCatalog::GetCar(CarIndex).Id;
		SaveProgress();
	}
}

void UApexGameInstance::SetPaint(const FLinearColor& Color)
{
	SetCarPaint(GetSelectedCarIndex(), Color);
}

void UApexGameInstance::SetCarPaint(int32 CarIndex, const FLinearColor& Color)
{
	if (!Save || !IsCarOwned(CarIndex))
	{
		return;
	}
	const FApexCarSpec& Car = ApexCatalog::GetCar(CarIndex);
	if (Color.Equals(Car.DefaultPaint, 0.002f))
	{
		Save->PaintByCar.Remove(Car.Id);
	}
	else
	{
		Save->PaintByCar.Add(Car.Id, Color);
	}
	SaveProgress();
}

bool UApexGameInstance::IsCarOwned(int32 CarIndex) const
{
	return Save && Save->OwnedCars.Contains(ApexCatalog::GetCar(CarIndex).Id);
}

int32 UApexGameInstance::GetNumOwnedCars() const
{
	return Save ? Save->OwnedCars.Num() : 0;
}

bool UApexGameInstance::BuyCar(int32 CarIndex)
{
	if (!Save || IsCarOwned(CarIndex))
	{
		return false;
	}
	const FApexCarSpec& Car = ApexCatalog::GetCar(CarIndex);
	if (Save->Credits < Car.Price)
	{
		return false;
	}
	Save->Credits -= Car.Price;
	Save->OwnedCars.AddUnique(Car.Id);
	Save->SelectedCar = Car.Id;
	SaveProgress();
	UE_LOG(LogApex, Display, TEXT("ApexSave: bought %s for %d CR (%d left)"), *Car.Id.ToString(), Car.Price, Save->Credits);
	return true;
}

FName UApexGameInstance::GetSelectedTrack() const
{
	return Save ? ApexCatalog::GetTrack(Save->SelectedTrack).Id : ApexCatalog::GetTracks()[0].Id;
}

void UApexGameInstance::SelectTrack(FName TrackId)
{
	if (Save)
	{
		const FName NewTrack = ApexCatalog::GetTrack(TrackId).Id;
		// The lap count belongs to the track: switching (menu or -ApexTrack) picks up the laps last raced there, so a
		// 1-lap harbor setup does not carry over to the canyon. -ApexLaps is applied after this and still wins.
		if (NewTrack != Save->SelectedTrack)
		{
			LapOverride = GetSavedLapOverride(NewTrack);
		}
		Save->SelectedTrack = NewTrack;
		SaveProgress();
	}
}

int32 UApexGameInstance::GetLapCount() const
{
	return LapOverride > 0 ? LapOverride : ApexCatalog::GetTrack(GetSelectedTrack()).DefaultLaps;
}

int32 UApexGameInstance::GetSavedLapOverride(FName TrackId) const
{
	const int32* Laps = Save ? Save->LapsByTrack.Find(ApexCatalog::GetTrack(TrackId).Id) : nullptr;
	return Laps ? FMath::Max(0, *Laps) : 0;
}

void UApexGameInstance::CommitRaceSetup()
{
	if (!Save)
	{
		return;
	}
	const FName Track = GetSelectedTrack();
	if (LapOverride > 0 && LapOverride != ApexCatalog::GetTrack(Track).DefaultLaps)
	{
		Save->LapsByTrack.Add(Track, LapOverride);
	}
	else
	{
		Save->LapsByTrack.Remove(Track);
	}
	Save->NumOpponents = NumOpponents;
	Save->bTraffic = bTrafficEnabled;
	SaveProgress();
}

void UApexGameInstance::StartRace()
{
	LastResult = FApexRaceResult();
	LastRewards = FApexRaceRewards();
	// Another track: the last one's city or canyon would stay in memory for the whole session (the map load collects it).
	if (LastRacedTrack != NAME_None && LastRacedTrack != GetSelectedTrack())
	{
		if (UApexAssetRegistry* Registry = GetSubsystem<UApexAssetRegistry>())
		{
			Registry->ReleaseLoaded();
		}
	}
	LastRacedTrack = GetSelectedTrack();
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/Race")));
}

void UApexGameInstance::ReturnToMenu()
{
	bReturningFromRace = true;
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/MainMenu")));
}

EApexMenuScreen UApexGameInstance::ConsumeMenuEntryScreen()
{
	const bool bFromRace = bReturningFromRace;
	bReturningFromRace = false;
	return bFromRace ? EApexMenuScreen::Garage : EApexMenuScreen::Title;
}

int32 UApexGameInstance::GetCredits() const
{
	return Save ? Save->Credits : 0;
}

void UApexGameInstance::AddCredits(int32 Amount)
{
	if (Save)
	{
		Save->Credits = FMath::Max(0, Save->Credits + Amount);
		SaveProgress();
	}
}

int32 UApexGameInstance::PositionBonus(int32 Position)
{
	switch (Position)
	{
	case 1: return 3000;
	case 2: return 2000;
	case 3: return 1500;
	default: return 600;
	}
}

int32 UApexGameInstance::XPForLevel(int32 Level)
{
	// 1000, 2200, 3600, ... between levels: each level asks 200 XP more than the last.
	const int32 L = FMath::Clamp(Level, 1, MaxDriverLevel) - 1;
	return 1000 * L + 100 * L * (L - 1);
}

int32 UApexGameInstance::LevelForXP(int32 XP)
{
	int32 Level = 1;
	while (Level < MaxDriverLevel && XP >= XPForLevel(Level + 1))
	{
		++Level;
	}
	return Level;
}

float UApexGameInstance::LevelProgress01(int32 XP)
{
	const int32 Level = LevelForXP(XP);
	if (Level >= MaxDriverLevel)
	{
		return 1.f;
	}
	const int32 From = XPForLevel(Level);
	const int32 To = XPForLevel(Level + 1);
	return FMath::Clamp(float(XP - From) / float(FMath::Max(1, To - From)), 0.f, 1.f);
}

int32 UApexGameInstance::XPForResult(const FApexRaceResult& Result)
{
	int32 Placing = 150;
	switch (Result.Position)
	{
	case 1: Placing = 600; break;
	case 2: Placing = 450; break;
	case 3: Placing = 350; break;
	default: break;
	}
	return FMath::Max(0, Result.Score) / 5 + Placing;
}

void UApexGameInstance::SubmitRaceResult(const FApexRaceResult& Result)
{
	LastResult = Result;
	LastResult.bValid = true;
	if (!Save)
	{
		return;
	}

	FApexRaceRewards R;
	R.bValid = true;
	R.PositionBonus = PositionBonus(Result.Position);
	R.ScoreBonus = FMath::Max(0, Result.CreditsEarned - R.PositionBonus);
	R.XPBefore = Save->TotalXP;
	R.LevelBefore = LevelForXP(Save->TotalXP);
	R.XPEarned = XPForResult(Result);
	Save->TotalXP += R.XPEarned;
	R.LevelAfter = LevelForXP(Save->TotalXP);
	for (int32 L = R.LevelBefore + 1; L <= R.LevelAfter; ++L)
	{
		R.LevelBonus += LevelUpBonus(L);
	}
	LastResult.CreditsEarned = FMath::Max(0, Result.CreditsEarned) + R.LevelBonus;

	Save->Credits += LastResult.CreditsEarned;
	Save->TotalTakedowns += Result.Takedowns;
	Save->RacesPlayed++;
	if (Result.Position == 1)
	{
		Save->RacesWon++;
	}
	if (Result.Position >= 1 && Result.Position <= 3)
	{
		Save->Podiums++;
	}
	if (Result.BestLap > 0.f)
	{
		float& Best = Save->BestLapByTrack.FindOrAdd(Result.TrackId);
		if (Best <= 0.f || Result.BestLap < Best)
		{
			R.bNewBestLap = true;
			Best = Result.BestLap;
		}
	}
	LastRewards = R;
	SaveProgress();
	UE_LOG(LogApex, Display, TEXT("ApexSave: race result P%d/%d score=%d credits=+%d (position %d, score %d, level %d) xp=+%d level %d->%d; %s"),
		Result.Position, Result.NumRacers, Result.Score, LastResult.CreditsEarned, R.PositionBonus, R.ScoreBonus, R.LevelBonus,
		R.XPEarned, R.LevelBefore, R.LevelAfter, *DescribeSave());
}

float UApexGameInstance::GetBestLap(FName TrackId) const
{
	const float* Best = Save ? Save->BestLapByTrack.Find(TrackId) : nullptr;
	return Best ? *Best : 0.f;
}

int32 UApexGameInstance::GetTotalXP() const
{
	return Save ? Save->TotalXP : 0;
}

int32 UApexGameInstance::GetRacesPlayed() const
{
	return Save ? Save->RacesPlayed : 0;
}

int32 UApexGameInstance::GetRacesWon() const
{
	return Save ? Save->RacesWon : 0;
}

int32 UApexGameInstance::GetPodiums() const
{
	return Save ? Save->Podiums : 0;
}

float UApexGameInstance::GetMasterVolume() const
{
	return Save ? Save->MasterVolume : 1.f;
}

void UApexGameInstance::SetMasterVolume(float V)
{
	if (Save)
	{
		Save->MasterVolume = FMath::Clamp(V, 0.f, 1.f);
		SaveProgress();
	}
}

float UApexGameInstance::GetMusicVolume() const
{
	return Save ? Save->MusicVolume : 1.f;
}

void UApexGameInstance::SetMusicVolume(float V)
{
	if (Save)
	{
		Save->MusicVolume = FMath::Clamp(V, 0.f, 1.f);
		SaveProgress();
	}
}
