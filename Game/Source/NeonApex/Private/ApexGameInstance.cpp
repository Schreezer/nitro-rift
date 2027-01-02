#include "ApexGameInstance.h"
#include "ApexLens.h"
#include "ApexSaveGame.h"
#include "ApexOnline.h"
#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexHUD.h"
#include "ApexMenuWidgets.h"
#include "ApexMenuGameMode.h"
#include "Misc/Crc.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "ApexRaceGameMode.h"
#include "ApexRaceGameState.h"
#include "ApexVehicle.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Misc/FileHelper.h"
#include "UnrealClient.h"
#include "Widgets/SViewport.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	const TCHAR* GApexDefaultSlot = TEXT("ApexProfile");
	constexpr int32 GApexSaveVersion = 3;

	// Only a successfully read, incomplete initial seed with no primary may start over.
	// An I/O failure must not turn the sole surviving copy into a writable starter save.
	constexpr bool ProtectProfile(bool bReadError, bool bPrimary, bool bLoaded, int32 Version)
	{
		return bReadError || (bLoaded ? Version > GApexSaveVersion : bPrimary);
	}
	static_assert(ProtectProfile(true, false, false, 0));  // unreadable recovery only
	static_assert(ProtectProfile(true, true, true, 3));    // transient primary failure, older backup
	static_assert(!ProtectProfile(false, false, false, 0)); // incomplete first seed
	static_assert(ProtectProfile(false, true, false, 0));  // both copies damaged

	bool EncodeProfile(UApexSaveGame* Profile, TArray<uint8>& Bytes)
	{
		if (!UGameplayStatics::SaveGameToMemory(Profile, Bytes) || Bytes.Num() < 32) { return false; }
		// Append a trailer so Unreal readers still see a standard GVAS archive.
		const uint32 Checksum = FCrc::MemCrc32(Bytes.GetData(), Bytes.Num());
		Bytes.Append(reinterpret_cast<const uint8*>("NRC3"), 4);
		Bytes.Append(reinterpret_cast<const uint8*>(&Checksum), sizeof(Checksum));
		return true;
	}
}

bool UApexGameInstance::IsFlowTest()
{
	static const bool bFlow = FParse::Param(FCommandLine::Get(), TEXT("ApexFlowTest"));
	return bFlow;
}

void UApexGameInstance::Init()
{
	Super::Init();
	Session = MakeShared<FApexOnline>();
	Session->Init(this);
	LoadOrCreate();

	FString ScriptFile;
	if (FParse::Value(FCommandLine::Get(), TEXT("ApexKeys="), ScriptFile) && FFileHelper::LoadFileToStringArray(KeyScript, *ScriptFile))
	{
		UE_LOG(LogApex, Display, TEXT("ApexKeys: %d lines from %s"), KeyScript.Num(), *ScriptFile);
		KeyScriptSince = FPlatformTime::Seconds();
		KeyScriptHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UApexGameInstance::TickKeyScript));
	}
}

void UApexGameInstance::Shutdown()
{
	FTSTicker::GetCoreTicker().RemoveTicker(KeyScriptHandle);
	if (Session) { Session->Shutdown(); }
	Super::Shutdown();
}

// -ApexKeys=<file>, one command per line, run in order ('#' starts a comment):
//   key <Key> [s]       press and let go after s seconds (0.08), e.g. "key Enter", "key Gamepad_FaceButton_Bottom"
//   click <x> <y>       left click at a fraction of the window (0..1); move <x> <y> only points there. The system's own
//                       cursor is not touched.
//   wait <state> [s]    until title, main, garage, track, settings, prerace, countdown, racing, paused, finished or results,
//                       s seconds at most (90); logs how long it took
//   burst <name> <n>    n frames in a row, one shot each
//   until <m>           until the player has driven that far since the start line (all laps)
//   photo <name> <x> <y> <z> <look x> <look y> <look z> <fov> [f-stop]    a picture of the race without HUD: time nearly stops
//                       and a camera takes the place given in metres ahead, right and up from the player's car, focused on the
//                       car (full-frame f-stop, 1.4)
//   sleep <s> | shot <name> | cmd <console command> | save (logs the save) | quit
namespace
{
	FString DescribeState(const UApexGameInstance* GI)
	{
		if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(GI))
		{
			const APlayerController* PC = GI->GetFirstLocalPlayerController();
			const AApexHUD* HUD = PC ? PC->GetHUD<AApexHUD>() : nullptr;
			if (HUD && HUD->IsResultsOpen()) { return TEXT("results"); }
			if (HUD && HUD->IsPauseMenuOpen()) { return TEXT("paused"); }
			switch (GM->GetPhase())
			{
			case EApexRacePhase::PreRace:   return TEXT("prerace");
			case EApexRacePhase::Countdown: return TEXT("countdown");
			case EApexRacePhase::Racing:    return TEXT("racing");
			default:                        return TEXT("finished");
			}
		}
		return ApexMenu::ScreenName(ApexMenu::ActiveScreen());
	}

	void InjectMouse(const FVector2D& At01, bool bClick)
	{
		if (!FSlateApplication::IsInitialized() || !GEngine || !GEngine->GameViewport || !GEngine->GameViewport->GetGameViewportWidget())
		{
			return;
		}
		const FGeometry& G = GEngine->GameViewport->GetGameViewportWidget()->GetCachedGeometry();
		const FVector2D At = G.LocalToAbsolute(FVector2D(G.GetLocalSize()) * At01);
		FSlateApplication& App = FSlateApplication::Get();
		const TSet<FKey> None;
		const TSet<FKey> Left = { EKeys::LeftMouseButton };
		const FPointerEvent Move(0, At, At - FVector2D(1.0, 0.0), None, EKeys::Invalid, 0.f, App.GetModifierKeys());
		ApexMenu::PointerRests(false);   // the real pointer stays where it is: let this one count
		App.ProcessMouseMoveEvent(Move);
		if (bClick)
		{
			App.ProcessMouseButtonDownEvent(nullptr, FPointerEvent(0, At, At, Left, EKeys::LeftMouseButton, 0.f, App.GetModifierKeys()));
			App.ProcessMouseButtonUpEvent(FPointerEvent(0, At, At, None, EKeys::LeftMouseButton, 0.f, App.GetModifierKeys()));
		}
	}
}

bool UApexGameInstance::TickPhoto(const TArray<FString>& Arg)
{
	APlayerController* PC = GetFirstLocalPlayerController();
	const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this);
	AApexVehicle* Car = GM ? GM->GetPlayerVehicle() : nullptr;
	if (!PC || !Car || Arg.Num() < 9)
	{
		return true;
	}
	if (KeyScriptBurst == 0)
	{
		auto At = [&Arg](int32 i) { return FVector(FCString::Atof(*Arg[i]), FCString::Atof(*Arg[i + 1]), FCString::Atof(*Arg[i + 2])) * 100.0; };
		const FTransform Frame(FRotator(0.f, Car->GetActorRotation().Yaw, 0.f), Car->GetActorLocation());
		const FVector Eye = Frame.TransformPosition(At(2));
		ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(Eye, (Frame.TransformPosition(At(5)) - Eye).Rotation());
		if (!Cam)
		{
			return true;
		}
		Cam->GetCameraComponent()->SetConstraintAspectRatio(false);
		Cam->GetCameraComponent()->SetFieldOfView(FCString::Atof(*Arg[8]));
		ApexLens::Focus(Cam->GetCameraComponent(), (float)FVector::Dist(Eye, Frame.TransformPosition(At(5))), Arg.IsValidIndex(9) ? FCString::Atof(*Arg[9]) : 1.4f);
		UGameplayStatics::SetGlobalTimeDilation(this, 0.01f);
		PhotoFrom = PC->GetViewTarget();
		PhotoCamera = Cam;
		PC->SetViewTarget(Cam);
	}
	if (PC->MyHUD)
	{
		PC->MyHUD->bShowHUD = false;
	}
	// A second for the textures and the temporal image, then the shot, then back.
	++KeyScriptBurst;
	if (KeyScriptBurst == 70)
	{
		FScreenshotRequest::RequestScreenshot(Arg[1] + TEXT(".png"), /*bShowUI=*/false, /*bAddFilenameSuffix=*/false);
	}
	if (KeyScriptBurst < 74)
	{
		return false;
	}
	KeyScriptBurst = 0;
	if (PC->MyHUD)
	{
		PC->MyHUD->bShowHUD = true;
	}
	PC->SetViewTarget(PhotoFrom.IsValid() ? PhotoFrom.Get() : Car);
	if (PhotoCamera.IsValid())
	{
		PhotoCamera->Destroy();
	}
	UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
	return true;
}

bool UApexGameInstance::TickKeyScript(float DeltaTime)
{
	const double Now = FPlatformTime::Seconds();
	for (int32 i = KeyScriptHeld.Num() - 1; i >= 0; --i)
	{
		if (Now >= KeyScriptHeld[i].Value)
		{
			ApexMenu::InjectKey(FKey(KeyScriptHeld[i].Key), false);
			KeyScriptHeld.RemoveAt(i);
		}
	}
	if (Now < KeyScriptNext || !GetWorld() || !GetWorld()->HasBegunPlay())
	{
		return true;
	}
	if (!KeyScript.IsValidIndex(KeyScriptLine))
	{
		return KeyScriptHeld.Num() > 0;
	}
	TArray<FString> Arg;
	const FString Line = KeyScript[KeyScriptLine].TrimStartAndEnd();
	Line.ParseIntoArrayWS(Arg);
	auto Next = [this, Now]() { ++KeyScriptLine; KeyScriptSince = Now; };
	if (Arg.Num() == 0 || Arg[0].StartsWith(TEXT("#")))
	{
		Next();
		return true;
	}
	const FString State = DescribeState(this);
	auto Number = [&Arg](int32 i, float Default) { return Arg.IsValidIndex(i) ? FCString::Atof(*Arg[i]) : Default; };
	if (Arg[0] == TEXT("wait"))
	{
		const bool bThere = Arg.IsValidIndex(1) && Arg[1] == State;
		if (bThere || Now - KeyScriptSince > Number(2, 90.f))
		{
			UE_LOG(LogApex, Display, TEXT("ApexKeys: %s '%s' after %.2f s"), bThere ? TEXT("reached") : TEXT("NEVER reached"), Arg.IsValidIndex(1) ? *Arg[1] : TEXT("?"), Now - KeyScriptSince);
			Next();
		}
		return true;
	}
	if (Arg[0] == TEXT("burst") && Arg.IsValidIndex(1))
	{
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s_%02d.png"), *Arg[1], KeyScriptBurst), /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
		if (++KeyScriptBurst >= int32(Number(2, 8.f)))
		{
			KeyScriptBurst = 0;
			Next();
		}
		return true;
	}
	if (Arg[0] == TEXT("until"))
	{
		const AApexRaceGameState* GS = GetWorld()->GetGameState<AApexRaceGameState>();
		const FApexRacerStanding* Me = GS ? GS->GetPlayerStanding() : nullptr;
		if ((Me && Me->TotalProgress >= Number(1, 0.f) * 100.f) || Now - KeyScriptSince > 240.0)
		{
			Next();
		}
		return true;
	}
	if (Arg[0] == TEXT("photo"))
	{
		if (TickPhoto(Arg))
		{
			UE_LOG(LogApex, Display, TEXT("ApexKeys: [%s] %s"), *State, *Line);
			Next();
		}
		return true;
	}
	UE_LOG(LogApex, Display, TEXT("ApexKeys: [%s] %s"), *State, *Line);
	Next();
	if (Arg[0] == TEXT("key") && Arg.IsValidIndex(1))
	{
		const FKey Key(*Arg[1]);
#if !UE_BUILD_SHIPPING
		// NullRHI has no focused window or Slate paint pass. Drive the same key handlers
		// and advance only their transitions, never the race or its result.
		if (SlotName.StartsWith(TEXT("CareerQA")) && FParse::Param(FCommandLine::Get(), TEXT("nullrhi"))
			&& FParse::Param(FCommandLine::Get(), TEXT("ApexHeadlessKeys")))
		{
			if (auto* Menu = GetWorld()->GetAuthGameMode<AApexMenuGameMode>()) { Menu->ScriptKey(Key); }
			else if (APlayerController* PC = GetFirstLocalPlayerController())
			{
				if (AApexHUD* HUD = PC->GetHUD<AApexHUD>()) { HUD->ScriptResultKey(Key); }
			}
			KeyScriptNext = Now + 0.12;
			return true;
		}
#endif
		ApexMenu::InjectKey(Key, true);
		KeyScriptHeld.Add({ Key.GetFName(), Now + Number(2, 0.08f) });
		KeyScriptNext = Now + 0.12;
	}
	else if (Arg[0] == TEXT("click") || Arg[0] == TEXT("move"))
	{
		InjectMouse(FVector2D(Number(1, 0.5f), Number(2, 0.5f)), Arg[0] == TEXT("click"));
		KeyScriptNext = Now + 0.12;
	}
	else if (Arg[0] == TEXT("sleep"))
	{
		KeyScriptNext = Now + Number(1, 1.f);
	}
	else if (Arg[0] == TEXT("shot") && Arg.IsValidIndex(1))
	{
		FScreenshotRequest::RequestScreenshot(Arg[1] + TEXT(".png"), /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
		KeyScriptNext = Now + 0.25;
	}
	else if (Arg[0] == TEXT("cmd"))
	{
		GEngine->Exec(GetWorld(), *Line.RightChop(4));
	}
	else if (Arg[0] == TEXT("save"))
	{
		UE_LOG(LogApex, Display, TEXT("ApexKeys: %s"), *DescribeSave());
	}
	else if (Arg[0] == TEXT("quit"))
	{
		FPlatformMisc::RequestExit(false);
	}
	return true;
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
	FString SlotArg;
	FParse::Value(Cmd, TEXT("ApexSaveSlot="), SlotArg);
	int32 Grant = 0;
	FParse::Value(Cmd, TEXT("ApexGrantCredits="), Grant);
	LoadProfile(SlotArg.IsEmpty() ? FString(GApexDefaultSlot) : SlotArg, FParse::Param(Cmd, TEXT("ApexFreshSave")), Grant);
}

void UApexGameInstance::LoadProfile(const FString& Name, bool bFresh, int32 Grant)
{
	SlotName = Name;
	PendingBackup.Reset();
	bReadOnly = bRecovered = bWriteFailed = false;
	bSettled = true;
	RaceEvent = INDEX_NONE;
	const FString Backup = SlotName + TEXT("_Recovery");
	if (bFresh)
	{
		for (const FString& Slot : {SlotName, Backup})
		{
			if (UGameplayStatics::DoesSaveGameExist(Slot, 0)) { UGameplayStatics::DeleteGameInSlot(Slot, 0); }
		}
	}

	const bool bPrimary = UGameplayStatics::DoesSaveGameExist(SlotName, 0);
	const bool bBackup = UGameplayStatics::DoesSaveGameExist(Backup, 0);
	bool bReadError = false;
	auto LoadSlot = [&bReadError](const FString& Slot, TArray<uint8>& Bytes) -> UApexSaveGame*
	{
		if (!UGameplayStatics::LoadDataFromSlot(Bytes, Slot, 0))
		{
			bReadError = true;
			return nullptr;
		}
		if (Bytes.Num() < 32) { return nullptr; }
		// Verify the whole v3 payload before deserializing. A partial UObject can look like a fresh profile.
		if (FMemory::Memcmp(Bytes.GetData(), "GVAS", 4) != 0) { return nullptr; }
		const int32 Size = Bytes.Num() - 8;
		const bool bChecked = FMemory::Memcmp(Bytes.GetData() + Size, "NRC3", 4) == 0;
		if (bChecked)
		{
			uint32 Expected = 0;
			FMemory::Memcpy(&Expected, Bytes.GetData() + Size + 4, sizeof(Expected));
			if (FCrc::MemCrc32(Bytes.GetData(), Size) != Expected) { return nullptr; }
		}
		UApexSaveGame* Profile = Cast<UApexSaveGame>(UGameplayStatics::LoadGameFromMemory(Bytes));
		if (!Profile || bChecked) { return Profile; }
		if (Profile->SaveVersion == GApexSaveVersion) { return nullptr; } // lost the trailer
		// Legacy archives have no checksum. Confirm that Unreal can consume the full
		// property stream without a read error, including engine-version-specific trailers.
		FMemoryReader Reader = UGameplayStatics::StripSaveGameHeader(Bytes);
		FObjectAndNameAsStringProxyArchive Archive(Reader, false);
		UApexSaveGame* Legacy = NewObject<UApexSaveGame>();
		Legacy->Serialize(Archive);
		return Reader.IsError() || Archive.IsError() ? nullptr : Legacy;
	};
	TArray<uint8> PrimaryBytes, RecoveryBytes;
	Save = bPrimary ? LoadSlot(SlotName, PrimaryBytes) : nullptr;
	if (!Save && bBackup)
	{
		Save = LoadSlot(Backup, RecoveryBytes);
		bRecovered = Save != nullptr;
	}
	else if (Save && (!bBackup || !UGameplayStatics::LoadDataFromSlot(RecoveryBytes, Backup, 0) || RecoveryBytes != PrimaryBytes))
	{
		PendingBackup = MoveTemp(PrimaryBytes);
	}
	const bool bLoaded = Save != nullptr;
	// An incomplete backup alone can be the interrupted seed of a brand-new profile.
	bReadOnly = ProtectProfile(bReadError, bPrimary, bLoaded, Save ? Save->SaveVersion : 0);
	if (bReadOnly) { UE_LOG(LogApex, Warning, TEXT("ApexSave: protected unreadable or newer profile")); }
	if (bRecovered) { UE_LOG(LogApex, Display, TEXT("ApexSave: recovered from backup")); }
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

	// Missing maps on pre-campaign profiles mean zero progress. Never derive rewards from old races.
	Save->Credits = ApexCareer::Balance(Save->Credits, 0);
	Save->TotalXP = FMath::Max(0, Save->TotalXP);
	for (auto& Entry : Save->PartsByCar) { Entry.Value = FMath::Clamp(Entry.Value, 0, 3); }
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
	if (Grant > 0)
	{
		Save->Credits = ApexCareer::Balance(Save->Credits, Grant);
		UE_LOG(LogApex, Display, TEXT("ApexSave: -ApexGrantCredits added %d"), Grant);
	}

	// Seed recovery from the starting state before the first mutation ever reaches disk.
	if (!bReadOnly && !bPrimary && !bLoaded && !EncodeProfile(Save, PendingBackup)) { bReadOnly = true; }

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
	return FString::Printf(TEXT("credits=%d owned=[%s] car=%s paints=[%s] track=%s laps=%d opponents=%d traffic=%d xp=%d level=%d races=%d wins=%d podiums=%d takedowns=%d clears=%d stars=%d parts=%d"),
		Save->Credits, *Owned, *Save->SelectedCar.ToString(), *Paints, *Save->SelectedTrack.ToString(), GetLapCount(), NumOpponents,
		bTrafficEnabled ? 1 : 0, Save->TotalXP, LevelForXP(Save->TotalXP), Save->RacesPlayed, Save->RacesWon, Save->Podiums, Save->TotalTakedowns, GetCampaignClears(), GetCampaignStars(), Save->PartsByCar.Num());
}

FString UApexGameInstance::SaveNotice() const
{
	if (bReadOnly) { return TEXT("PROFILE PROTECTED  /  PROGRESS NOT SAVED"); }
	if (bWriteFailed) { return TEXT("SAVE FAILED  /  CHECK DEVICE STORAGE"); }
	if (bRecovered) { return TEXT("PROFILE RESTORED FROM BACKUP"); }
	return FString();
}

bool UApexGameInstance::SaveProgress()
{
	if (!Save || bReadOnly) { return false; }
	if (SlotName.IsEmpty()) { bWriteFailed = true; return false; }
	auto WriteVerified = [](const FString& Slot, const TArray<uint8>& Payload)
	{
		TArray<uint8> Verify;
		return !Slot.IsEmpty() && UGameplayStatics::SaveDataToSlot(Payload, Slot, 0) &&
			UGameplayStatics::LoadDataFromSlot(Verify, Slot, 0) && Payload == Verify;
	};
	const FString Backup = SlotName + TEXT("_Recovery");
	if (!PendingBackup.IsEmpty())
	{
		if (!WriteVerified(Backup, PendingBackup))
		{
			bWriteFailed = true;
			UE_LOG(LogApex, Warning, TEXT("ApexSave: could not preserve original profile, primary untouched"));
			return false;
		}
		PendingBackup.Reset();
	}
	Save->SaveVersion = GApexSaveVersion;
	TArray<uint8> Bytes;
	const FString Staging = SlotName + TEXT("_Pending");
	// Verify the candidate in a disposable slot first. The successful primary write
	// is the commit point. A later recovery read failure must never undo a charge in RAM.
	bWriteFailed = !EncodeProfile(Save, Bytes);
	if (!bWriteFailed)
	{
		bWriteFailed = !WriteVerified(Staging, Bytes) || !UGameplayStatics::SaveDataToSlot(Bytes, SlotName, 0);
		UGameplayStatics::DeleteGameInSlot(Staging, 0);
	}
	if (bWriteFailed)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexSave: could not write slot '%s'"), *SlotName);
		return false;
	}
	if (!WriteVerified(Backup, Bytes))
	{
		PendingBackup = MoveTemp(Bytes);
		UE_LOG(LogApex, Warning, TEXT("ApexSave: could not update recovery copy"));
	}
	return true;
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
	if (!Save || bReadOnly || Online().IsOnlineRace() || !ApexCatalog::GetCars().IsValidIndex(CarIndex) || IsCarOwned(CarIndex))
	{
		return false;
	}
	const FApexCarSpec& Car = ApexCatalog::GetCar(CarIndex);
	if (Save->Credits < Car.Price)
	{
		return false;
	}
	UApexSaveGame* Previous = DuplicateObject<UApexSaveGame>(Save, this);
	Save->Credits -= Car.Price;
	Save->OwnedCars.AddUnique(Car.Id);
	Save->SelectedCar = Car.Id;
	if (!SaveProgress()) { Save = Previous; return false; }
	UE_LOG(LogApex, Display, TEXT("ApexSave: bought %s for %d CR (%d left)"), *Car.Id.ToString(), Car.Price, Save->Credits);
	return true;
}

FName UApexGameInstance::GetSelectedTrack() const
{
	if (Session && Online().IsOnlineRace()) { return TEXT("neon_harbor"); }
	if (ApexCareer::Valid(RaceEvent)) { return ApexCareer::Tour[RaceEvent].Canyon ? FName("solar_canyon") : FName("neon_harbor"); }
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
	if (Session && Online().IsOnlineRace()) { return 1; }
	if (ApexCareer::Valid(RaceEvent)) { return ApexCareer::Tour[RaceEvent].Laps; }
	return LapOverride > 0 ? LapOverride : ApexCatalog::GetTrack(GetSelectedTrack()).DefaultLaps;
}

int32 UApexGameInstance::GetSavedLapOverride(FName TrackId) const
{
	const int32* Laps = Save ? Save->LapsByTrack.Find(ApexCatalog::GetTrack(TrackId).Id) : nullptr;
	return Laps ? FMath::Max(0, *Laps) : 0;
}

void UApexGameInstance::CommitRaceSetup()
{
	if (!Save || ApexCareer::Valid(RaceEvent) || Online().IsOnlineRace())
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

void UApexGameInstance::PrepareNextRace()
{
	if (ApexCareer::Valid(RaceEvent))
	{
		bReturningToTour = true;
		return;
	}
	const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
	const FName Now = GetSelectedTrack();
	const int32 Index = Tracks.IndexOfByPredicate([Now](const FApexTrackInfo& T) { return T.Id == Now; });
	SelectTrack(Tracks[(Index + 1) % Tracks.Num()].Id);
	bNextRace = true;
}

void UApexGameInstance::ReturnToMenu()
{
	RaceEvent = INDEX_NONE;
	bSettled = true;
	bReturningFromOnline = Online().IsOnlineRace();
	Online().Leave();
	bReturningFromRace = true;
	++TimesBack;
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/MainMenu")));
}

EApexMenuScreen UApexGameInstance::ConsumeMenuEntryScreen()
{
	const bool bFromRace = bReturningFromRace;
	bReturningFromRace = false;
	const bool bToTracks = bNextRace;
	bNextRace = false;
	if (bReturningFromOnline) { bReturningFromOnline = false; return EApexMenuScreen::Online; }
	if (bReturningToTour) { bReturningToTour = false; return EApexMenuScreen::Campaign; }
	return bFromRace ? (bToTracks ? EApexMenuScreen::TrackSelect : EApexMenuScreen::Garage) : EApexMenuScreen::Title;
}

int32 UApexGameInstance::GetCredits() const
{
	return Save ? Save->Credits : 0;
}

void UApexGameInstance::AddCredits(int32 Amount)
{
	if (Save && !Online().IsOnlineRace())
	{
		Save->Credits = ApexCareer::Balance(Save->Credits, Amount);
		SaveProgress();
	}
}

int32 UApexGameInstance::PositionBonus(int32 Position)
{
	return ApexCareer::PositionPay(Position);
}

int32 UApexGameInstance::XPForLevel(int32 Level)
{
	// 1000, 2200, 3600, ... between levels: each level asks 200 XP more than the last.
	return ApexCareer::LevelThreshold(FMath::Clamp(Level, 1, MaxDriverLevel));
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
	return ApexCareer::Experience(Result.Score, Result.Position, Result.NumRacers);
}

void UApexGameInstance::SubmitRaceResult(const FApexRaceResult& Result, int32 GoalProgress)
{
	if (!Save || bSettled || Online().IsOnlineRace() || !Result.bValid || Result.Position < 1 ||
		Result.Position > Result.NumRacers || Result.TrackId != GetSelectedTrack()) { return; }
	bSettled = true;
	LastResult = Result;
	UApexSaveGame* Previous = DuplicateObject<UApexSaveGame>(Save, this);
	FApexRaceRewards R;
	R.bValid = true;
	const int32 Laps = FMath::Clamp(GetLapCount(), 1, 6);
	R.PositionBonus = ApexCareer::RacePay(PositionBonus(Result.Position), Result.NumRacers, Laps);
	R.ScoreBonus = ApexCareer::ScorePay(Result.Score, Laps);
	if (ApexCareer::Valid(RaceEvent))
	{
		const auto& Event = ApexCareer::Tour[RaceEvent];
		const auto Award = ApexCareer::Settle(RaceEvent, GetEventMask(RaceEvent), Result.Position, Result.NumRacers, GoalProgress);
		Save->EventStars.Add(FName(UTF8_TO_TCHAR(Event.Id)), Award.Mask);
		R.GoalProgress = GoalProgress;
		R.EventBonus = Award.Credits;
		R.NewStars = ApexCareer::Stars(Award.Added);
		if (Award.Prize)
		{
			const FName Id(UTF8_TO_TCHAR(Event.Prize));
			const int32 CarIndex = ApexCatalog::FindCarIndex(Id);
			if (CarIndex != INDEX_NONE)
			{
				const FApexCarSpec& Car = ApexCatalog::GetCar(CarIndex);
				if (IsCarOwned(CarIndex))
				{
					R.EventBonus += Car.Price;
					R.Prize = FString::Printf(TEXT("OWNED  +%d CR"), Car.Price);
				}
				else
				{
					Save->OwnedCars.AddUnique(Id);
					R.Prize = Car.DisplayName.ToString() + TEXT(" UNLOCKED");
				}
			}
		}
	}
	R.XPBefore = Save->TotalXP;
	R.LevelBefore = LevelForXP(Save->TotalXP);
	R.XPEarned = FMath::Min(XPForResult(Result), FMath::Max(0, XPForLevel(MaxDriverLevel) - R.XPBefore));
	Save->TotalXP += R.XPEarned;
	R.LevelAfter = LevelForXP(Save->TotalXP);
	for (int32 L = R.LevelBefore + 1; L <= R.LevelAfter; ++L)
	{
		R.LevelBonus += LevelUpBonus(L);
	}
	LastResult.CreditsEarned = FMath::Min(999999999 - Save->Credits, R.PositionBonus + R.ScoreBonus + R.LevelBonus + R.EventBonus);

	Save->Credits += LastResult.CreditsEarned;
	Save->TotalTakedowns = ApexCareer::Balance(Save->TotalTakedowns, Result.Takedowns);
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
	if (!SaveProgress())
	{
		Save = Previous;
		LastResult.CreditsEarned = 0;
		R = FApexRaceRewards();
		R.bNotSaved = R.bValid = true;
		R.XPBefore = Save->TotalXP;
		R.LevelBefore = R.LevelAfter = GetDriverLevel();
	}
	LastRewards = R;
	UE_LOG(LogApex, Display, TEXT("ApexTour: event=%d skill=%d newStars=%d eventCR=%d prize=%s saved=%d"),
		RaceEvent, GoalProgress, R.NewStars, R.EventBonus, *R.Prize, !R.bNotSaved);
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

bool UApexGameInstance::IsTiltSteering() const
{
	return Save && Save->bTiltSteering;
}

int32 UApexGameInstance::GetTiltSensitivity() const
{
	return Save ? FMath::Clamp(Save->TiltSensitivity, 0, 2) : 1;
}

void UApexGameInstance::SetMobileSteering(bool bTilt, int32 Sensitivity)
{
	Sensitivity = FMath::Clamp(Sensitivity, 0, 2);
	if (Save && (Save->bTiltSteering != bTilt || Save->TiltSensitivity != Sensitivity))
	{
		Save->bTiltSteering = bTilt;
		Save->TiltSensitivity = Sensitivity;
		SaveProgress();
	}
}

bool UApexGameInstance::IsRumbleOn() const
{
	return !Save || Save->bRumble;
}

void UApexGameInstance::SetRumbleOn(bool bOn)
{
	if (Save && Save->bRumble != bOn)
	{
		Save->bRumble = bOn;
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
