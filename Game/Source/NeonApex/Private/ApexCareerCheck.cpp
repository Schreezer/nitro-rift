// Runs on the game thread with a transient instance and a unique disposable slot.
// No map travel, network session or changes to the player's actual profile.
#if !UE_BUILD_SHIPPING
#include "ApexGameInstance.h"
#include "ApexOnline.h"
#include "ApexCatalog.h"
#include "ApexSaveGame.h"
#include "Engine/Engine.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/ScopeExit.h"

struct FApexCareerCheck
{
	// No socket, travel, room or fabricated network result. Simulate the session state
	// on a throwaway instance and compare the actual on-disk profile byte for byte.
	static bool CheckGrid(UApexGameInstance* GI)
	{
		using namespace ApexCareer;
		GI->SelectTrack(TEXT("solar_canyon"));
		GI->LapOverride = 4;
		GI->CommitRaceSetup();
		const auto& Stock = ApexCatalog::GetCar(0);
		if (Stock.Id != TEXT("sparrow") || !GI->FitPart(0, Part::Engine) ||
			!GI->FitPart(1, Part::Grip) || GI->RaceCar().TopSpeedKmh <= Stock.TopSpeedKmh) { return false; }
		GI->SelectCar(1);
		const FApexCarSpec Equipped = GI->RaceCar();
		if (Equipped.Id != TEXT("bulldog") || Equipped.Handling <= ApexCatalog::GetCar(1).Handling) { return false; }
		const FString Before = GI->DescribeSave();
		TArray<uint8> Primary, Recovery;
		const FString Backup = GI->SlotName + TEXT("_Recovery");
		if (!UGameplayStatics::LoadDataFromSlot(Primary, GI->SlotName, 0) ||
			!UGameplayStatics::LoadDataFromSlot(Recovery, Backup, 0)) { return false; }
		// Arm settlement deliberately so the network guard must reject the stale callback.
		if (!GI->ChooseEvent(0)) { return false; }
		GI->BeginOfflineRace();
		GI->Online().bInRace = true;
		const FApexCarSpec Grid = GI->RaceCar();
		if (Grid.Id != Stock.Id || Grid.TopSpeedKmh != Stock.TopSpeedKmh || Grid.Accel0To100 != Stock.Accel0To100 ||
			Grid.Handling != Stock.Handling || Grid.Nitro != Stock.Nitro || GI->TunedCar(0).TopSpeedKmh != Stock.TopSpeedKmh ||
			GI->ChooseEvent(1) || GI->FitPart(1, Part::Boost) || GI->BuyCar(2)) { return false; }
		FApexRaceResult Result;
		Result.bValid = true;
		Result.TrackId = TEXT("neon_harbor");
		Result.NumRacers = 3;
		Result.Position = 1;
		Result.Score = 30000;
		GI->SubmitRaceResult(Result, Result.Score);
		GI->AddCredits(500);
		GI->RaceEvent = INDEX_NONE;
		if (GI->GetSelectedTrack() != Result.TrackId || GI->GetLapCount() != 1) { return false; }
		GI->CommitRaceSetup();
		GI->Online().Leave();
		TArray<uint8> After;
		return GI->DescribeSave() == Before && !GI->LastResult.bValid && GI->RaceCar().Id == Equipped.Id &&
			GI->RaceCar().Handling == Equipped.Handling && GI->GetLapCount() == 4 &&
			UGameplayStatics::LoadDataFromSlot(After, GI->SlotName, 0) && After == Primary &&
			UGameplayStatics::LoadDataFromSlot(After, Backup, 0) && After == Recovery;
	}

	static bool Run()
	{
		using namespace ApexCareer;
		const FString Slot = TEXT("CareerQA_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Backup = Slot + TEXT("_Recovery");
		ON_SCOPE_EXIT
		{
			UGameplayStatics::DeleteGameInSlot(Slot, 0);
			UGameplayStatics::DeleteGameInSlot(Backup, 0);
			UGameplayStatics::DeleteGameInSlot(Slot + TEXT("_Pending"), 0);
		};
		auto Open = [&]()
		{
			auto* Instance = NewObject<UApexGameInstance>(GEngine);
			Instance->Session = MakeShared<FApexOnline>(); // never initialized, no network or tick
			Instance->LoadProfile(Slot, false, 0);
			return Instance;
		};
		// Interrupted seed, then an interrupted first primary write with intact seed.
		const TArray<uint8> Partial = { 1, 2, 3 };
		if (!UGameplayStatics::SaveDataToSlot(Partial, Backup, 0)) { return false; }
		auto* GI = Open();
		if (GI->IsProfileProtected() || GI->PendingBackup.IsEmpty() ||
			!UGameplayStatics::SaveDataToSlot(GI->PendingBackup, Backup, 0) ||
			!UGameplayStatics::SaveDataToSlot(Partial, Slot, 0)) { return false; }
		GI = Open();
		if (!GI->bRecovered || GI->IsProfileProtected()) { return false; }
		UE_LOG(LogApex, Display, TEXT("CareerCheck: interrupted first save recovered"));
		if (GI->GetCredits() != 5000 || GI->GetNumOwnedCars() != 2 || GI->ChooseEvent(1)) { return false; }
		UE_LOG(LogApex, Display, TEXT("CareerCheck: stock=%d"), GI->GetCredits());
		const int32 Expected[] = { 6950, 8560, 10370 };
		for (int32 i = 0; i < Count; ++i)
		{
			if (!GI->ChooseEvent(i)) { return false; }
			GI->BeginOfflineRace();
			FApexRaceResult FinishLine;
			FinishLine.bValid = true;
			FinishLine.TrackId = GI->GetSelectedTrack();
			FinishLine.Position = FinishLine.NumRacers = Tour[i].Rivals + 1;
			GI->SubmitRaceResult(FinishLine, 0);
			const int32 Bank = GI->GetCredits();
			if (i < 3 && Bank != Expected[i]) { return false; }
			if (GI->GetEventMask(i) != Finish || GI->GetLastRewards().EventBonus != Tour[i].FirstClear) { return false; }
			GI->SubmitRaceResult(FinishLine, 0);
			if (GI->GetCredits() != Bank) { return false; }
			GI = Open();
			GI->SubmitRaceResult(FinishLine, 0); // stale callback after cold start
			if (GI->GetCredits() != Bank || GI->GetCampaignClears() != i+1 || GI->GetRacesPlayed() != i+1) { return false; }
			UE_LOG(LogApex, Display, TEXT("CareerCheck: finish-only %d after reopen=%d"), i+1, Bank);
			if (i == 0)
			{
				if (!GI->FitPart(0, Part::Engine) || GI->FitPart(0, Part::Engine)) { return false; }
				if (GI->GetCredits() != Bank - 900 || GI->GetTier(0, Part::Engine) != 1) { return false; }
				// Keep the no-spend scenario separate from the first-purchase check.
				GI->Save->PartsByCar.Reset();
				GI->Save->Credits = Bank;
				if (!GI->SaveProgress()) { return false; }
			}
		}
		if (GI->GetNumOwnedCars() != 5 || GI->GetCampaignStars() != 12) { return false; }
		if (!CheckGrid(GI)) { return false; }
		UE_LOG(LogApex, Display, TEXT("CareerCheck: offline tuning, stock grid, no online writes, offline restoration passed"));
		GI = Open();
		if (GI->GetSelectedTrack() != TEXT("solar_canyon") || GI->GetLapCount() != 4 ||
			GI->RaceCar().Id != TEXT("bulldog") || GI->GetTier(1, Part::Grip) != 1) { return false; }
		// Keep the car but clear its event to model an already-owned chapter reward.
		GI->Save->EventStars.Remove(FName(UTF8_TO_TCHAR(Tour[3].Id)));
		if (!GI->ChooseEvent(3)) { return false; }
		GI->BeginOfflineRace();
		FApexRaceResult Final;
		Final.TrackId = GI->GetSelectedTrack();
		Final.bValid = true;
		Final.Position = 1;
		Final.NumRacers = 5;
		GI->SubmitRaceResult(Final, 2);
		if (GI->GetLastRewards().EventBonus != 1600 + 500 + 750 + 9500) { return false; }
		GI->BeginOfflineRace();
		GI->SubmitRaceResult(Final, 2);
		if (GI->GetLastRewards().EventBonus || GI->GetNumOwnedCars() != 5) { return false; }
		UE_LOG(LogApex, Display, TEXT("CareerCheck: prizes and duplicate compensation passed"));

		TArray<uint8> Data;
		if (!UGameplayStatics::LoadDataFromSlot(Data, Slot, 0) || Data.Num() < 32) { return false; }
		Data[Data.Num()/2] ^= 1;
		const int32 Before = GI->GetCredits();
		if (!UGameplayStatics::SaveDataToSlot(Data, Slot, 0)) { return false; }
		GI = Open();
		if (!GI->bRecovered || GI->GetCredits() != Before || GI->GetCampaignClears() != Count) { return false; }
		Data.SetNum(16);
		if (!UGameplayStatics::SaveDataToSlot(Data, Backup, 0)) { return false; }
		GI = Open();
		if (!GI->IsProfileProtected() || GI->SaveProgress() || GI->FitPart(0, Part::Grip)) { return false; }
		UE_LOG(LogApex, Display, TEXT("CareerCheck: corrupt primary recovered, two invalid slots protected"));

		for (int32 Version : {0, 2, 99})
		{
			auto* Legacy = NewObject<UApexSaveGame>();
			Legacy->SaveVersion = Version;
			Legacy->Credits = 12345;
			Legacy->TotalXP = 350000;
			Legacy->bCustomPaint = true;
			Legacy->SelectedPaint = FLinearColor::Blue;
			if (Version >= 2) { Legacy->PaintByCar.Add(Legacy->SelectedCar, FLinearColor::Blue); }
			if (!UGameplayStatics::SaveGameToSlot(Legacy, Slot, 0)) { return false; }
			GI = Open();
			if (GI->GetCredits() != 12345 || GI->GetTotalXP() != 350000 || GI->GetCampaignClears() ||
				!GI->GetSelectedPaint().Equals(FLinearColor::Blue)) { return false; }
			if (Version == 99) { return GI->IsProfileProtected() && !GI->SaveProgress(); }
			if (GI->PendingBackup.IsEmpty() || !GI->SaveProgress()) { return false; }
			GI = Open();
			if (GI->GetCredits() != 12345 || !GI->GetSelectedPaint().Equals(FLinearColor::Blue)) { return false; }
			// A validated but uncommitted candidate must never become a purchase after a reopen.
			GI->Save->Credits -= 8000;
			GI->Save->OwnedCars.AddUnique(TEXT("kestrel"));
			if (!UGameplayStatics::SaveGameToSlot(GI->Save, Slot + TEXT("_Pending"), 0)) { return false; }
			GI = Open();
			if (GI->GetCredits() != 12345 || GI->IsCarOwned(2)) { return false; }
			GI->SlotName.Reset(); // reject an empty destination without touching any other file
			if (GI->BuyCar(2) || GI->FitPart(0, Part::Engine) || !GI->bWriteFailed || GI->GetCredits() != 12345 ||
				GI->IsCarOwned(2) || GI->GetTier(0, Part::Engine) != 0) { return false; }
			UE_LOG(LogApex, Display, TEXT("CareerCheck: legacy %d migrated, failed-write rollback passed"), Version);
		}
		return false;
	}
};

static FAutoConsoleCommand GCheckCareer(TEXT("apex.Career.Verify"), TEXT("Check settlement and migration on an isolated profile."),
	FConsoleCommandDelegate::CreateLambda([]()
	{
		const bool bPassed = FApexCareerCheck::Run();
		UE_LOG(LogApex, Display, TEXT("CareerCheck: %s"), bPassed ? TEXT("PASS") : TEXT("FAIL"));
	}));
#endif
