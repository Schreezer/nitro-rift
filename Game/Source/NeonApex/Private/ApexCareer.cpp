#include "ApexCareer.h"
#include "ApexGameInstance.h"
#include "ApexCatalog.h"
#include "ApexOnline.h"
#include "ApexSaveGame.h"

int32 UApexGameInstance::GetEventMask(int32 Index) const
{
	if (!Save || !ApexCareer::Valid(Index)) { return 0; }
	const int32 Mask = Save->EventStars.FindRef(FName(UTF8_TO_TCHAR(ApexCareer::Tour[Index].Id)));
	return (Mask & ApexCareer::Finish) ? (Mask & 7) : 0;
}

int32 UApexGameInstance::GetCampaignClears() const
{
	int32 Count = 0;
	while (Count < ApexCareer::Count && GetEventMask(Count)) { ++Count; }
	return Count;
}

int32 UApexGameInstance::GetCampaignStars() const
{
	int32 Total = 0;
	for (int32 i = 0; i < ApexCareer::Count; ++i) { Total += ApexCareer::Stars(GetEventMask(i)); }
	return Total;
}

bool UApexGameInstance::ChooseEvent(int32 Index)
{
	if (!ApexCareer::Valid(Index) || !Save || Online().IsOnlineRace() || Index > GetCampaignClears()) { return false; }
	RaceEvent = Index;
	return true;
}

namespace
{
	FName PartKey(FName CarId, ApexCareer::Part Part)
	{
		const TCHAR* Suffix = Part == ApexCareer::Part::Engine ? TEXT("_engine") :
			Part == ApexCareer::Part::Grip ? TEXT("_grip") : TEXT("_boost");
		return FName(*(CarId.ToString() + Suffix));
	}
}

int32 UApexGameInstance::GetTier(int32 Car, ApexCareer::Part Part) const
{
	return Save && ApexCatalog::GetCars().IsValidIndex(Car) && IsCarOwned(Car)
		? Save->PartsByCar.FindRef(PartKey(ApexCatalog::GetCar(Car).Id, Part)) : 0;
}

FApexCarSpec UApexGameInstance::TunedCar(int32 Car) const
{
	FApexCarSpec Spec = ApexCatalog::GetCar(Car);
	if (Online().IsOnlineRace()) { return Spec; }
	const int32 EngineTier = GetTier(Car, ApexCareer::Part::Engine);
	Spec.TopSpeedKmh = ApexCareer::TopSpeed(Spec.TopSpeedKmh, EngineTier);
	Spec.Accel0To100 = ApexCareer::AccelTime(Spec.Accel0To100, EngineTier);
	Spec.Handling = ApexCareer::Meter(Spec.Handling, GetTier(Car, ApexCareer::Part::Grip));
	Spec.Nitro = ApexCareer::Meter(Spec.Nitro, GetTier(Car, ApexCareer::Part::Boost));
	return Spec;
}

FApexCarSpec UApexGameInstance::RaceCar() const
{
	return Online().IsOnlineRace() ? ApexCatalog::GetCar(0) : TunedCar(GetSelectedCarIndex());
}

bool UApexGameInstance::FitPart(int32 Car, ApexCareer::Part Part)
{
	if (!Save || bReadOnly || Online().IsOnlineRace() || !ApexCatalog::GetCars().IsValidIndex(Car) ||
		!IsCarOwned(Car) || Part > ApexCareer::Part::Boost || Part < ApexCareer::Part::Engine) { return false; }
	const FApexCarSpec& Base = ApexCatalog::GetCar(Car);
	const int32 Tier = GetTier(Car, Part);
	const float Stock = Part == ApexCareer::Part::Grip ? Base.Handling : Part == ApexCareer::Part::Boost ? Base.Nitro : 0.f;
	if (!ApexCareer::CanFit(Tier, Stock, GetCampaignClears(), GetCredits())) { return false; }
	UApexSaveGame* Previous = DuplicateObject<UApexSaveGame>(Save, this);
	Save->PartsByCar.Add(PartKey(Base.Id, Part), Tier + 1);
	Save->Credits -= ApexCareer::Cost(Tier);
	if (!SaveProgress()) { Save = Previous; return false; }
	UE_LOG(LogApex, Display, TEXT("ApexTour: fitted %s tier=%d credits=%d"), *PartKey(Base.Id, Part).ToString(), Tier + 1, GetCredits());
	return true;
}
