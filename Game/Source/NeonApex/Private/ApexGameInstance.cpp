#include "ApexGameInstance.h"
#include "ApexSaveGame.h"
#include "ApexOnline.h"
#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexHUD.h"
#include "ApexMenuWidgets.h"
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
//   photo <name> <x> <y> <z> <look x> <look y> <look z> <fov>    a picture of the race without HUD: time nearly stops and a
//                       camera takes the place given in metres ahead, right and up from the player's car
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
	if (Session && Online().IsOnlineRace()) { return TEXT("neon_harbor"); }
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

void UApexGameInstance::PrepareNextRace()
{
	const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
	const FName Now = GetSelectedTrack();
	const int32 Index = Tracks.IndexOfByPredicate([Now](const FApexTrackInfo& T) { return T.Id == Now; });
	SelectTrack(Tracks[(Index + 1) % Tracks.Num()].Id);
	bNextRace = true;
}

void UApexGameInstance::ReturnToMenu()
{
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
	return bFromRace ? (bToTracks ? EApexMenuScreen::TrackSelect : EApexMenuScreen::Garage) : EApexMenuScreen::Title;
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
	if (Online().IsOnlineRace()) { return; }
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
