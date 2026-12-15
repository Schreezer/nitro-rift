#include "ApexGameInstance.h"
#include "ApexSaveGame.h"
#include "ApexCatalog.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"

static const TCHAR* GApexSlot = TEXT("ApexProfile");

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
	if (UGameplayStatics::DoesSaveGameExist(GApexSlot, 0))
	{
		Save = Cast<UApexSaveGame>(UGameplayStatics::LoadGameFromSlot(GApexSlot, 0));
	}
	if (!Save)
	{
		Save = Cast<UApexSaveGame>(UGameplayStatics::CreateSaveGameObject(UApexSaveGame::StaticClass()));
	}
	// Starter cars are always owned.
	for (const FApexCarSpec& Car : ApexCatalog::GetCars())
	{
		if (Car.Price <= 0)
		{
			Save->OwnedCars.AddUnique(Car.Id);
		}
	}
	if (ApexCatalog::FindCarIndex(Save->SelectedCar) == INDEX_NONE)
	{
		Save->SelectedCar = ApexCatalog::GetCars()[0].Id;
	}
}

void UApexGameInstance::SaveProgress()
{
	if (Save)
	{
		UGameplayStatics::SaveGameToSlot(Save, GApexSlot, 0);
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
	if (Save && Save->bCustomPaint)
	{
		return Save->SelectedPaint;
	}
	return GetSelectedCar().DefaultPaint;
}

void UApexGameInstance::SelectCar(int32 CarIndex)
{
	if (Save && IsCarOwned(CarIndex))
	{
		Save->SelectedCar = ApexCatalog::GetCar(CarIndex).Id;
		Save->bCustomPaint = false;
		SaveProgress();
	}
}

void UApexGameInstance::SetPaint(const FLinearColor& Color)
{
	if (Save)
	{
		Save->SelectedPaint = Color;
		Save->bCustomPaint = true;
		SaveProgress();
	}
}

bool UApexGameInstance::IsCarOwned(int32 CarIndex) const
{
	return Save && Save->OwnedCars.Contains(ApexCatalog::GetCar(CarIndex).Id);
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
	Save->bCustomPaint = false;
	SaveProgress();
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
		Save->SelectedTrack = ApexCatalog::GetTrack(TrackId).Id;
		SaveProgress();
	}
}

int32 UApexGameInstance::GetLapCount() const
{
	return LapOverride > 0 ? LapOverride : ApexCatalog::GetTrack(GetSelectedTrack()).DefaultLaps;
}

void UApexGameInstance::StartRace()
{
	LastResult = FApexRaceResult();
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/Race")));
}

void UApexGameInstance::ReturnToMenu()
{
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/MainMenu")));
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

void UApexGameInstance::SubmitRaceResult(const FApexRaceResult& Result)
{
	LastResult = Result;
	LastResult.bValid = true;
	if (!Save)
	{
		return;
	}
	Save->Credits += FMath::Max(0, Result.CreditsEarned);
	Save->TotalTakedowns += Result.Takedowns;
	if (Result.Position == 1)
	{
		Save->RacesWon++;
	}
	if (Result.BestLap > 0.f)
	{
		float& Best = Save->BestLapByTrack.FindOrAdd(Result.TrackId);
		if (Best <= 0.f || Result.BestLap < Best)
		{
			Best = Result.BestLap;
		}
	}
	SaveProgress();
}

float UApexGameInstance::GetBestLap(FName TrackId) const
{
	const float* Best = Save ? Save->BestLapByTrack.Find(TrackId) : nullptr;
	return Best ? *Best : 0.f;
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
