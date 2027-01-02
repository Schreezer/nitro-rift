#include "ApexHUD.h"
#include "ApexInputConfig.h"
#include "ApexPlayerController.h"
#include "ApexVehicle.h"
#include "ApexTrack.h"
#include "ApexRaceGameMode.h"
#include "ApexRaceGameState.h"
#include "ApexGameInstance.h"
#include "ApexOnline.h"
#include "ApexCatalog.h"
#include "ApexUIStyle.h"
#include "ApexMenuWidgets.h"
#include "ApexHudText.h"
#if PLATFORM_IOS
#include "ApexMobileDrive.h"
#endif
#include "ApexTrackShow.h"

#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "RenderUtils.h"
#include "GlobalRenderResources.h"
#include "TextureResource.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Fonts/FontMeasure.h"
#include "Math/RandomStream.h"
#include "Misc/CString.h"
#include "HAL/IConsoleManager.h"
#include "Camera/PlayerCameraManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"

#define LOCTEXT_NAMESPACE "ApexHUD"

namespace
{
	TAutoConsoleVariable<int32> CVarHudDemo(
		TEXT("apex.HUD.Demo"), 0,
		TEXT("HUD self-test: 1 = cycle fake callouts, chips, banners, place changes, a linked drift chain and a wrong-way warning ")
		TEXT("during the race (display only: no score, no gameplay effect)."));

	TAutoConsoleVariable<int32> CVarHudGlass(
		TEXT("apex.HUD.Glass"), 1,
		TEXT("1: the mini-map has a dark glass behind it. 0: only its line (cost comparisons)."));

	TAutoConsoleVariable<int32> CVarHudCover(
		TEXT("apex.HUD.Cover"), 1,
		TEXT("1: a race opens under the loading cover until the race game mode's curtain goes up. 0: without it."));

	FORCEINLINE FLinearColor WithA(const FLinearColor& C, float Alpha)
	{
		return FLinearColor(C.R, C.G, C.B, FMath::Clamp(Alpha, 0.f, 1.f));
	}

	/** Premultiplied colour for additive passes (works whether the blend uses SrcAlpha or One). */
	FORCEINLINE FLinearColor Premul(const FLinearColor& C, float Alpha)
	{
		const float K = FMath::Clamp(Alpha, 0.f, 1.f);
		return FLinearColor(C.R * K, C.G * K, C.B * K, K);
	}

	/** Distance of every corner block from the screen edge (1080-high units). */
	constexpr float Margin = 28.f;

	FORCEINLINE float Saturate(float X) { return FMath::Clamp(X, 0.f, 1.f); }

	/** "12,345" into a caller buffer without allocating. */
	void FormatGroupedInt(TCHAR* Buf, int32 Len, int32 Value)
	{
		TCHAR Tmp[24];
		int32 N = 0;
		const bool bNeg = Value < 0;
		uint32 V = bNeg ? uint32(-int64(Value)) : uint32(Value);
		int32 Digits = 0;
		do
		{
			if (Digits > 0 && Digits % 3 == 0)
			{
				Tmp[N++] = TEXT(',');
			}
			Tmp[N++] = TCHAR(TEXT('0') + (V % 10));
			V /= 10;
			++Digits;
		} while (V > 0 && N < 20);
		if (bNeg)
		{
			Tmp[N++] = TEXT('-');
		}
		int32 O = 0;
		while (N > 0 && O < Len - 1)
		{
			Buf[O++] = Tmp[--N];
		}
		Buf[O] = 0;
	}
}

AApexHUD::AApexHUD()
{
	PrimaryActorTick.bCanEverTick = false;
	bShowHUD = true;
}

void AApexHUD::BeginPlay()
{
	Super::BeginPlay();

	BuildStrings();

	TriBatch.Reserve(4096);
	LoadKit();
	MapPoints.Reserve(256);
	MapScratch.Reserve(256);

	TextList = MakeShared<FApexHudTextList>();
	if (GEngine && GEngine->GameViewport)
	{
		TextLayer = SNew(SApexHudText, TextList.ToSharedRef());
		GEngine->GameViewport->AddViewportWidgetContent(TextLayer.ToSharedRef(), -20);   // under every menu overlay
	}

	PhaseStartTime = 0.0;
	bFirstFrame = true;

	if (CVarHudCover.GetValueOnGameThread() != 0 && FApp::CanEverRender())
	{
		ShowCover(false, true, LOCTEXT("CoverKicker", "LOADING"), FText::GetEmpty());
		bCovered = Cover.IsValid();
	}
}

void AApexHUD::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnbindAll();
	RemoveOverlay(OnlineOverlay);
	OnlineOverlay.Reset();
	RemoveOverlay(PauseMenu);
	RemoveOverlay(ResultsScreen);
	RemoveOverlay(TextLayer);
	RemoveOverlay(SettingsScreen);
	RemoveOverlay(Cover);
	SettingsScreen.Reset();
	Cover.Reset();
	PauseMenu.Reset();
	ResultsScreen.Reset();
	TextLayer.Reset();
	bPauseOpen = false;
	bResultsOpen = false;
	Super::EndPlay(EndPlayReason);
}

void AApexHUD::LoadKit()
{
	if (bKitLoaded)
	{
		return;
	}
	bKitLoaded = true;
	static const TCHAR* const Paths[TexNum] = {
		TEXT("position/T_UI_HUD_Position_1"), TEXT("position/T_UI_HUD_Position_2"), TEXT("position/T_UI_HUD_Position_3"), TEXT("position/T_UI_HUD_Position_4"),
		TEXT("position/T_UI_HUD_Position_5"), TEXT("position/T_UI_HUD_Position_6"), TEXT("position/T_UI_HUD_Position_7"), TEXT("position/T_UI_HUD_Position_8"),
		TEXT("position/T_UI_HUD_Position_Blank"),
		TEXT("lap/T_UI_HUD_LapFrame"),
		TEXT("countdown/T_UI_Countdown_3"), TEXT("countdown/T_UI_Countdown_2"), TEXT("countdown/T_UI_Countdown_1"), TEXT("countdown/T_UI_Countdown_Go"),
	};
	int32 Missing = 0;
	for (int32 i = 0; i < TexNum; ++i)
	{
		Kit[i] = ApexUI::HudTexture(Paths[i]);
		if (!Kit[i])
		{
			++Missing;
			UE_LOG(LogTemp, Warning, TEXT("ApexHUD: kit texture %s not imported, drawing the procedural fallback"), Paths[i]);
		}
	}
	UE_LOG(LogTemp, Log, TEXT("ApexHUD: HUD kit %d/%d textures"), int32(TexNum) - Missing, int32(TexNum));
}

void AApexHUD::BuildStrings()
{
	Str.Position = LOCTEXT("Position", "POSITION");
	Str.Lap = LOCTEXT("Lap", "LAP");
	Str.Time = LOCTEXT("Time", "TIME");
	Str.LapTime = LOCTEXT("LapTime", "LAP");
	Str.Best = LOCTEXT("Best", "BEST");
	Str.Kmh = LOCTEXT("Kmh", "KM/H");
	Str.Nitro = LOCTEXT("Nitro", "NITRO");
	Str.ShockReady = LOCTEXT("ShockReady", "READY");
	Str.Tap = LOCTEXT("Tap", "TAP!");
	Str.Perfect = LOCTEXT("PerfectTier", "PERFECT");
	Str.Burning = LOCTEXT("Burning", "BOOST");
	Str.Shockwave = LOCTEXT("ShockwaveTier", "SHOCK");
	Str.WrongWay = LOCTEXT("WrongWay", "WRONG WAY");
	Str.TurnAround = LOCTEXT("TurnAround", "TURN AROUND");
	Str.Wrecked = LOCTEXT("Wrecked", "WRECKED");
	Str.Respawning = LOCTEXT("Respawning", "RESPAWNING");
	Str.Go = LOCTEXT("Go", "GO!");
	Str.FinalLap = LOCTEXT("FinalLap", "FINAL LAP");
	Str.Finish = LOCTEXT("Finish", "FINISH");
	Str.Drift = LOCTEXT("Drift", "DRIFT");
	Str.Air = LOCTEXT("Air", "AIR");
}

void AApexHUD::BuildFonts()
{
	struct FDef { EApexFont Face; float Size; };
	static const FDef Defs[FontNum] = {
		{ EApexFont::Display, 150.f }, // FontCountdown
		{ EApexFont::Display, 76.f },  // FontSpeed
		{ EApexFont::Display, 40.f },  // FontTime
		{ EApexFont::Display, 62.f },  // FontPosition
		{ EApexFont::Display, 46.f },  // FontBanner
		{ EApexFont::Display, 30.f },  // FontPopup
		{ EApexFont::Display, 26.f },  // FontMedium
		{ EApexFont::Bold, 15.f },     // FontSmall
		{ EApexFont::Bold, 11.f },     // FontTiny
		{ EApexFont::Display, 21.f },  // FontTag
	};

	FontScaleBuilt = S;
	TSharedPtr<FSlateFontMeasure> Measure;
	if (FSlateApplication::IsInitialized())
	{
		if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
		{
			Measure = Renderer->GetFontMeasureService();
		}
	}

	for (int32 F = 0; F < FontNum; ++F)
	{
		// Rasterise at the real pixel size (crisp at any resolution); Item.Scale is only used for animation.
		const int32 Size = FMath::Max(6, FMath::RoundToInt(Defs[F].Size * S));
		FApexHudFont& Font = Fonts[F];
		Font.Info = ApexUI::Font(Defs[F].Face, Size);
		Font.DigitAdvance = 0.f;
		Font.Shadow = Font.Info;
		Font.Shadow.OutlineSettings.OutlineSize = FMath::Max(1, FMath::RoundToInt((Size >= 24 ? 1.6f : 1.f) * S));
		Font.Shadow.OutlineSettings.OutlineColor = FLinearColor(0.f, 0.f, 0.012f, 0.35f);
		for (int32 C = 0; C < 128; ++C)
		{
			Font.Advance[C] = 0.f;
		}
		if (Measure.IsValid())
		{
			for (int32 C = 32; C < 127; ++C)
			{
				const FVector2D Sz(Measure->Measure(FString::Chr(TCHAR(C)), Font.Info)); // UE-API-CHECK: FSlateFontMeasure::Measure return type (FVector2D/FVector2f)
				Font.Advance[C] = float(Sz.X);
			}
			Font.Height = float(Measure->GetMaxCharacterHeight(Font.Info));
		}
		else
		{
			// Headless fallback: rough condensed metrics.
			for (int32 C = 32; C < 127; ++C)
			{
				Font.Advance[C] = float(Size) * 0.62f;
			}
			Font.Height = float(Size) * 1.35f;
		}
		for (int32 C = '0'; C <= '9'; ++C)
		{
			Font.DigitAdvance = FMath::Max(Font.DigitAdvance, Font.Advance[C]);
		}
	}
}

// =================================================================================================
// Bindings
// =================================================================================================

AApexRaceGameState* AApexHUD::GetRaceState() const
{
	UWorld* World = GetWorld();
	return World ? World->GetGameState<AApexRaceGameState>() : nullptr;
}

AApexRaceGameMode* AApexHUD::GetRaceMode() const
{
	UWorld* World = GetWorld();
	return World ? World->GetAuthGameMode<AApexRaceGameMode>() : nullptr;
}

EApexRacePhase AApexHUD::GetPhase() const
{
	if (const AApexRaceGameState* GS = GetRaceState())
	{
		return GS->Phase;
	}
	if (const AApexRaceGameMode* GM = GetRaceMode())
	{
		return GM->GetPhase();
	}
	return EApexRacePhase::Racing;
}

void AApexHUD::RefreshBindings()
{
	AApexVehicle* Current = Cast<AApexVehicle>(GetOwningPawn());
	if (!Current)
	{
		// The game mode may hold the view on an orbit camera before possessing: find the player's car.
		if (const AApexRaceGameState* GS = GetRaceState())
		{
			for (const FApexRacerStanding& St : GS->Standings)
			{
				if (St.bIsPlayer)
				{
					Current = St.Vehicle.Get();
					break;
				}
			}
		}
	}

	if (Current != BoundVehicle.Get())
	{
		if (AApexVehicle* Old = BoundVehicle.Get())
		{
			Old->OnScoreEvent.RemoveDynamic(this, &AApexHUD::HandleScoreEvent);
			Old->OnVictim.RemoveAll(this);
		}
		BoundVehicle = Current;
		if (Current)
		{
			Current->OnScoreEvent.AddUniqueDynamic(this, &AApexHUD::HandleScoreEvent);
			Current->OnVictim.AddUObject(this, &AApexHUD::HandleVictim);
			DisplayNitro = Current->GetNitroAmount();
		}
		DisplaySpeed = 0.f;
		LastTier = EApexNitroTier::Off;
		bWasWrecked = false;
	}

	AApexRaceGameMode* GM = GetRaceMode();
	if (GM != BoundGameMode.Get())
	{
		if (AApexRaceGameMode* OldGM = BoundGameMode.Get())
		{
			OldGM->OnPlayerRaceEvent.RemoveDynamic(this, &AApexHUD::HandleRaceEvent);
		}
		BoundGameMode = GM;
		if (GM)
		{
			GM->OnPlayerRaceEvent.AddUniqueDynamic(this, &AApexHUD::HandleRaceEvent);
		}
	}

	if (!bMapBuilt && Now >= NextMapAttempt)
	{
		TryBuildMinimap();
	}
}

void AApexHUD::UnbindAll()
{
	if (AApexVehicle* Old = BoundVehicle.Get())
	{
		Old->OnScoreEvent.RemoveDynamic(this, &AApexHUD::HandleScoreEvent);
		Old->OnVictim.RemoveAll(this);
	}
	BoundVehicle.Reset();
	if (AApexRaceGameMode* OldGM = BoundGameMode.Get())
	{
		OldGM->OnPlayerRaceEvent.RemoveDynamic(this, &AApexHUD::HandleRaceEvent);
	}
	BoundGameMode.Reset();
}

void AApexHUD::TryBuildMinimap()
{
	NextMapAttempt = Now + 0.5;
	AApexTrack* Track = AApexTrack::Get(this);
	if (!Track)
	{
		return;
	}
	const float Len = Track->GetLapLength();
	if (Len < 1000.f)
	{
		return;  // not built yet
	}
	const int32 N = 220;
	MapPoints.Reset(N);
	for (int32 i = 0; i < N; ++i)
	{
		const FVector L = Track->GetTransformAtDistance(Len * float(i) / float(N)).GetLocation();
		MapPoints.Add(FVector2D(L.X, L.Y));
	}
	MapCuts.Reset();
	for (int32 r = 1; r < Track->GetNumRoads(); ++r)
	{
		const TArray<FApexTrackSample>& Sm = Track->GetRoad(r).Samples;
		TArray<FVector2D>& Cut = MapCuts.AddDefaulted_GetRef();
		const int32 Num = Sm.Num() > 8 ? 28 : 0;
		for (int32 i = 0; i < Num; ++i)
		{
			const FVector& L = Sm[i * (Sm.Num() - 1) / (Num - 1)].Location;
			Cut.Add(FVector2D(L.X, L.Y));
		}
	}
	MapScratch.SetNumUninitialized(N);
	MapColor = ApexCatalog::GetTrack(Track->GetTrackId()).ThemeColor;
	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	SavedBestLap = GI ? GI->GetBestLap(Track->GetTrackId()) : 0.f;
	bMapBuilt = true;
}

// =================================================================================================
// Events -> popups
// =================================================================================================

void AApexHUD::HandleScoreEvent(EApexScoreEvent Event, float Value)
{
	OnGameplayEvent(Event, Value, false);
}

void AApexHUD::HandleRaceEvent(EApexScoreEvent Event, float Value)
{
	OnGameplayEvent(Event, Value, true);
}

void AApexHUD::HandleVictim(AActor* Victim, bool bRival)
{
	if (bRival)
	{
		// (Arrives just before the Takedown event, which shows it.)
		const AApexVehicle* Car = Cast<AApexVehicle>(Victim);
		VictimName = Car ? Car->RacerName : FText::GetEmpty();
	}
	else if (GetPhase() == EApexRacePhase::Racing)
	{
		PushTaggedPopup(FText::Format(LOCTEXT("Smash", "SMASH  +{0}"), FText::AsNumber(AApexRaceGameMode::SmashPoints)), ApexUI::Orange, 1.f, EApexScoreEvent::None);
	}
}

void AApexHUD::PushPopup(const FText& Text, FLinearColor Color, float Scale)
{
	PushCallout(Text, FText::GetEmpty(), Color, 2, EApexScoreEvent::None);
}

void AApexHUD::PushTaggedPopup(const FText& Text, const FLinearColor& Color, float Scale, EApexScoreEvent Tag)
{
	// Minor events: small chips stacked on the right edge, newest on top; the oldest falls off the end.
	if (Text.IsEmpty())
	{
		return;
	}
	const int32 Keep = FMath::Min(NumMinor, MaxMinor - 1);
	for (int32 i = Keep; i > 0; --i)
	{
		Minor[i] = Minor[i - 1];
	}
	NumMinor = Keep + 1;

	FApexHudPopup& P = Minor[0];
	P = FApexHudPopup();
	P.Text = Text;
	P.Color = Color;
	P.Scale = FMath::Clamp(Scale, 0.6f, 1.4f);
	P.Life = 1.7f;
	P.Y = 142.f;
	P.Tag = Tag;
}

void AApexHUD::PushCallout(const FText& Text, const FText& Sub, const FLinearColor& Color, int32 Priority, EApexScoreEvent Tag)
{
	if (Text.IsEmpty())
	{
		return;
	}
	int32 Slot = NumPopups;
	if (NumPopups >= MaxPopups)
	{
		// Full: the least important one that waits makes room, the older of two equals.
		Slot = 1;
		for (int32 i = 2; i < NumPopups; ++i)
		{
			if (Popups[i].Priority < Popups[Slot].Priority)
			{
				Slot = i;
			}
		}
		if (Popups[Slot].Priority > Priority)
		{
			return;
		}
		for (int32 i = Slot; i + 1 < NumPopups; ++i)
		{
			Popups[i] = Popups[i + 1];
		}
		Slot = NumPopups - 1;
	}
	else
	{
		++NumPopups;
	}
	FApexHudPopup& P = Popups[Slot];
	P = FApexHudPopup();
	P.Text = Text;
	P.Sub = Sub;
	P.Color = Color;
	P.Life = 1.5f;
	P.Priority = Priority;
	P.QueuedAt = Now;
	P.Tag = Tag;
}

void AApexHUD::ShowBanner(const FText& Text, const FText& Sub, const FLinearColor& Color, float Life)
{
	BannerText = Text;
	BannerSub = Sub;
	BannerColor = Color;
	BannerTime = Now;
	BannerLife = Life;
}

void AApexHUD::OnGameplayEvent(EApexScoreEvent Event, float Value, bool bFromRace)
{
	// Same event reported by both the car and the race in one frame: show it once.
	if (Event == LastEvent && bFromRace != bLastEventFromRace && FMath::IsNearlyEqual(Value, LastEventValue, 0.01f) && Now - LastEventTime < 0.05)
	{
		return;
	}
	if (GetPhase() == EApexRacePhase::Finished)
	{
		return;     // the race is over: the place is the news now
	}
	LastEvent = Event;
	LastEventValue = Value;
	LastEventTime = Now;
	bLastEventFromRace = bFromRace;

	FNumberFormattingOptions OneDecimal;
	OneDecimal.MinimumFractionalDigits = 1;
	OneDecimal.MaximumFractionalDigits = 1;

	const int32 Points = AApexRaceGameMode::PointsFor(Event, Value);
	const FText Plus = FText::Format(LOCTEXT("PlusPoints", "+{0}"), FText::AsNumber(Points));

	switch (Event)
	{
	case EApexScoreEvent::NearMiss:
	{
		NearMissChain = (Now - LastNearMissTime < 2.5) ? NearMissChain + 1 : 1;
		LastNearMissTime = Now;
		const FText Sub = NearMissChain > 1
			? FText::Format(LOCTEXT("NearMissChainSub", "x{0} CHAIN   {1}"), FText::AsNumber(NearMissChain), Plus)
			: Plus;
		// Chain into the near-miss callout that is up or waiting instead of queueing another.
		for (int32 i = 0; i < NumPopups; ++i)
		{
			FApexHudPopup& P = Popups[i];
			if (P.Tag == EApexScoreEvent::NearMiss && P.Age < P.Life - 0.3f)
			{
				P.Sub = Sub;
				P.Age = FMath::Min(P.Age, 0.25f);
				P.Punch = i == 0 ? 1.f : 0.f;
				P.QueuedAt = Now;
				return;
			}
		}
		PushCallout(LOCTEXT("NearMiss", "NEAR MISS"), Sub, ApexUI::HudCyan, 0, EApexScoreEvent::NearMiss);
		break;
	}
	case EApexScoreEvent::Takedown:
	{
		const bool bPayback = Value > 1.5f;
		const FText Sub = VictimName.IsEmpty() ? Plus : FText::Format(LOCTEXT("TakedownNameSub", "{0}   {1}"), VictimName, Plus);
		PushCallout(bPayback ? LOCTEXT("Payback", "PAYBACK") : LOCTEXT("Takedown", "TAKEDOWN"), Sub, bPayback ? ApexUI::Danger : ApexUI::HudMagenta, 4, Event);
		Popups[NumPopups - 1].Life = 2.2f;
		TakedownFlashTime = Now;
		break;
	}
	case EApexScoreEvent::KnockdownCombo:
	{
		const int32 Combo = FMath::RoundToInt(Value);
		if (Combo >= 2)
		{
			PushCallout(Combo == 2 ? LOCTEXT("Knockdown2", "DOUBLE TAKEDOWN") : (Combo == 3 ? LOCTEXT("Knockdown3", "TRIPLE TAKEDOWN")
				: FText::Format(LOCTEXT("Knockdown", "TAKEDOWN x{0}"), FText::AsNumber(Combo))), Plus, ApexUI::Gold, 4, Event);
			TakedownFlashTime = Now;
		}
		break;
	}
	case EApexScoreEvent::Drift:
		if (Value >= 1.f)
		{
			PushCallout(LOCTEXT("DriftPopup", "DRIFT"), FText::Format(LOCTEXT("DriftSub", "+{0}"), FText::AsNumber(FMath::RoundToInt(Value))),
				ApexUI::HudViolet, Value >= 1500.f ? 2 : 1, Event);
		}
		break;
	case EApexScoreEvent::BarrelRoll:
		PushCallout(LOCTEXT("BarrelRoll", "BARREL ROLL"), Plus, ApexUI::HudMagenta, 3, Event);
		break;
	case EApexScoreEvent::FlatSpin:
		PushCallout(LOCTEXT("FlatSpin", "FLAT SPIN"), Plus, ApexUI::Gold, 2, Event);
		break;
	case EApexScoreEvent::BigAir:
		PushCallout(LOCTEXT("BigAir", "BIG AIR"),
			FText::Format(LOCTEXT("BigAirSub", "{0} s   +{1}"), FText::AsNumber(Value, &OneDecimal), FText::AsNumber(FMath::RoundToInt(Value * 100.f))),
			ApexUI::HudAmber, 1, Event);
		break;
	case EApexScoreEvent::PerfectNitro:
		PushCallout(LOCTEXT("PerfectNitro", "PERFECT NITRO"), Plus, ApexUI::HudNitro, 1, Event);
		PerfectFlashTime = Now;
		break;
	case EApexScoreEvent::Shockwave:
		PushCallout(LOCTEXT("Shockwave", "SHOCKWAVE"), Plus, ApexUI::HudMagenta, 2, Event);
		if (Now - ShockTime > 0.5)
		{
			ShockTime = Now;
		}
		break;
	case EApexScoreEvent::Overtake:
		PushTaggedPopup(FText::Format(LOCTEXT("Overtake", "OVERTAKE  +{0}"), FText::AsNumber(Points)), ApexUI::Success, 1.f, Event);
		break;
	case EApexScoreEvent::Shortcut:
		PushTaggedPopup(FText::Format(LOCTEXT("Shortcut", "SHORTCUT  +{0}"), FText::AsNumber(Points)), ApexUI::HudCyan, 1.f, Event);
		break;
	case EApexScoreEvent::BoostPad:
		if (Now - LastBoostPopup > 1.2)
		{
			LastBoostPopup = Now;
			PushTaggedPopup(LOCTEXT("Boost", "BOOST PAD"), ApexUI::Orange, 1.f, Event);
		}
		break;
	case EApexScoreEvent::Slipstream:
		if (Now - LastSlipstreamPopup > 5.0)
		{
			LastSlipstreamPopup = Now;
			PushTaggedPopup(LOCTEXT("Slipstream", "SLIPSTREAM"), ApexUI::HudCyan, 1.f, Event);
		}
		break;
	case EApexScoreEvent::Wrecked:   // the WRECKED overlay covers this
	case EApexScoreEvent::None:
	default:
		break;
	}
}

// =================================================================================================
// Race state tracking (lap banners, countdown, finish)
// =================================================================================================

void AApexHUD::UpdateRaceState(const FApexRacerStanding* Me, EApexRacePhase Phase, int32 TotalLaps)
{
	if (Phase != LastPhase)
	{
		if (LastPhase == EApexRacePhase::Countdown && Phase == EApexRacePhase::Racing && Now - GoTime > 1.5)
		{
			GoTime = Now;
		}
		if (Phase == EApexRacePhase::Finished)
		{
			FinishedSince = Now;
			NumPopups = NumMinor = 0;     // nothing left over from the last corner under the flag
			BannerTime = -100.0;
			FinishText = (Me && Me->Position > 0)
				? FText::Format(LOCTEXT("FinishPlace", "{0} PLACE"), ApexUI::Ordinal(Me->Position))
				: FText::GetEmpty();
		}
		PhaseStartTime = Now;
		LastPhase = Phase;
	}

	const AApexRaceGameMode* GM = GetRaceMode();
	const int32 Num = GM ? GM->GetCountdownNumber() : -1;
	if (Num != LastCountdown)
	{
		if (Num > 0)
		{
			CountdownChangeTime = Now;
		}
		else if (Num == 0 && Now - GoTime > 1.5)
		{
			GoTime = Now;
		}
		LastCountdown = Num;
	}

	if (Me)
	{
		if (Phase == EApexRacePhase::Racing && !Me->bFinished)
		{
			if (LastLap >= 0 && Me->Lap > LastLap && TotalLaps > 1)
			{
				if (Me->Lap == TotalLaps - 1)
				{
					ShowBanner(Str.FinalLap, LOCTEXT("FinalLapSub", "EMPTY THE TANK"), ApexUI::Magenta, 2.8f);
				}
				else if (Me->Lap < TotalLaps)
				{
					ShowBanner(FText::Format(LOCTEXT("LapBanner", "LAP {0}/{1}"), FText::AsNumber(Me->Lap + 1), FText::AsNumber(TotalLaps)),
						FText::GetEmpty(), ApexUI::Cyan, 1.8f);
				}
			}
			if (LastPosition > 0 && Me->Position != LastPosition)
			{
				bPositionImproved = Me->Position < LastPosition;
				PositionChangeTime = Now;
			}
		}
		LastLap = Me->Lap;
		LastPosition = Me->Position;
	}
}

void AApexHUD::UpdateWrongWay(AApexVehicle* V, const FApexRacerStanding* Me, EApexRacePhase Phase)
{
	if (!V || Phase != EApexRacePhase::Racing || V->IsWrecked() || (Me && Me->bFinished))
	{
		bWrongWay = false;
		WrongWayAccum = 0.f;
		RightWayAccum = 0.f;
		return;
	}
	if (Now < NextWrongWayCheck)
	{
		return;
	}
	NextWrongWayCheck = Now + 0.1;

	AApexTrack* Track = AApexTrack::Get(this);
	if (!Track)
	{
		return;
	}
	FVector Vel = V->GetVelocity();
	Vel.Z = 0.f;
	const float SpeedKmh = float(Vel.Size()) * ApexConst::CmsToKmh;
	if (SpeedKmh > 25.f)
	{
		// Compare where we are going with where the road goes.
		const float Dist = Track->GetDistanceAlongTrack(V->GetActorLocation());
		FVector Fwd = Track->GetTransformAtDistance(Dist).GetRotation().GetForwardVector();
		Fwd.Z = 0.f;
		const float Dot = float(FVector::DotProduct(Vel.GetSafeNormal(), Fwd.GetSafeNormal()));
		if (Dot < -0.35f)
		{
			WrongWayAccum += 0.1f;
			RightWayAccum = 0.f;
		}
		else if (Dot > 0.2f)
		{
			RightWayAccum += 0.1f;
		}
	}
	if (!bWrongWay && WrongWayAccum >= 1.0f)
	{
		bWrongWay = true;
		WrongWayStart = Now;
	}
	if (RightWayAccum >= 0.4f)
	{
		bWrongWay = false;
		WrongWayAccum = 0.f;
	}
}

void AApexHUD::TickDemo(EApexRacePhase Phase)
{
	if (CVarHudDemo.GetValueOnGameThread() == 0 || Phase != EApexRacePhase::Racing)
	{
		return;
	}
	if (Now < DemoWrongWayUntil && !bWrongWay)
	{
		bWrongWay = true;
		WrongWayStart = Now;
	}
	if (Now < NextDemoTime)
	{
		return;
	}
	NextDemoTime = Now + 1.4;
	switch (DemoStep++ % 18)
	{
	case 0:  OnGameplayEvent(EApexScoreEvent::NearMiss, 0.f, false); break;
	case 1:  OnGameplayEvent(EApexScoreEvent::NearMiss, 1.f, false); OnGameplayEvent(EApexScoreEvent::Overtake, 50.f, false); break;
	case 2:  OnGameplayEvent(EApexScoreEvent::Takedown, 0.f, false); bPositionImproved = true; PositionChangeTime = Now; break;
	case 3:  OnGameplayEvent(EApexScoreEvent::Drift, 2450.f, false); OnGameplayEvent(EApexScoreEvent::BoostPad, 0.f, false); break;
	case 4:  OnGameplayEvent(EApexScoreEvent::BarrelRoll, 0.f, false); break;
	case 5:  OnGameplayEvent(EApexScoreEvent::BigAir, 1.8f, false); OnGameplayEvent(EApexScoreEvent::Slipstream, 0.f, false); break;
	case 6:  OnGameplayEvent(EApexScoreEvent::PerfectNitro, 0.f, false); break;
	case 7:  OnGameplayEvent(EApexScoreEvent::Shockwave, 0.f, false); break;
	case 8:  OnGameplayEvent(EApexScoreEvent::KnockdownCombo, 3.f, false); bPositionImproved = false; PositionChangeTime = Now; break;
	case 9:  OnGameplayEvent(EApexScoreEvent::FlatSpin, 0.f, false); OnGameplayEvent(EApexScoreEvent::Shortcut, 200.f, false); break;
	case 10: PushPopup(LOCTEXT("DemoPerfectStart", "PERFECT START!"), ApexUI::HudCyan, 1.2f); break;
	case 11: ShowBanner(LOCTEXT("DemoLap", "LAP 2/3"), FText::GetEmpty(), ApexUI::Cyan, 1.8f); break;
	case 12: ShowBanner(Str.FinalLap, LOCTEXT("DemoFinalLapSub", "EMPTY THE TANK"), ApexUI::Magenta, 2.4f); break;
	case 13: DemoWrongWayUntil = Now + 2.6; break;
	case 14: DemoDriftStart = Now; NextDemoTime = Now + 5.0; break;
	case 15: DemoNitroStart = Now; NextDemoTime = Now + 6.0; break;
	case 16: DemoFinishStart = Now; NextDemoTime = Now + 3.6; break;
	default: break;
	}
}

// =================================================================================================
// Main draw
// =================================================================================================

void AApexHUD::PostRender()
{
	TickCover();   // also while the HUD itself is hidden
	Super::PostRender();
}

void AApexHUD::DrawHUD()
{
	Super::DrawHUD();
	UWorld* World = GetWorld();
	if (!Canvas || !World)
	{
		return;
	}
	if (bLeaving)
	{
		return;
	}

	// UI clock: advances with real time (unaffected by slow-mo) but stops behind the pause menu, so banners,
	// countdown digits, flashes and the results safety net all freeze while paused. Every HUD timer is
	// stamped and compared against Now.
	const double RT = World->GetRealTimeSeconds();
	if (bFirstFrame)
	{
		Now = RT;
		Dt = 0.f;
	}
	else
	{
		const float RealDelta = (bPauseOpen && !OnlineOverlay.IsValid()) ? 0.f : FMath::Clamp(float(RT - LastRealTime), 0.f, 0.5f);
		Now += RealDelta;
		Dt = FMath::Min(RealDelta, 0.1f);
	}
	bFirstFrame = false;
	LastRealTime = RT;

	W = Canvas->ClipX;
	H = Canvas->ClipY;
#if PLATFORM_IOS
	SafeLeft = SafeRight = SafeTop = SafeBottom = 0.f;
	const FVector CanvasOrigin = Canvas->Canvas ? Canvas->Canvas->GetTransform().GetOrigin() : FVector::ZeroVector;
	if (UGameViewportClient* Viewport = World->GetGameViewport())
	{
		if (APlayerController* PC = GetOwningPlayerController())
		{
			if (ULocalPlayer* LP = PC->GetLocalPlayer())
			{
				Viewport->CalculateDeadZoneForAllSides(LP, Canvas, SafeTop, SafeBottom, SafeLeft, SafeRight, true);
				FVector2D ScreenSize = FVector2D::ZeroVector;
				Viewport->GetViewportSize(ScreenSize);
				const ApexMobile::HudAxis Horizontal{float(CanvasOrigin.X), W, float(ScreenSize.X)};
				const ApexMobile::HudAxis Vertical{float(CanvasOrigin.Y), H, float(ScreenSize.Y)};
				SafeLeft = Horizontal.Leading(SafeLeft);
				SafeRight = Horizontal.Trailing(SafeRight);
				SafeTop = Vertical.Leading(SafeTop);
				SafeBottom = Vertical.Trailing(SafeBottom);
			}
		}
	}
#endif
	if (TextList.IsValid())
	{
		TextList->Begin(GFrameCounter);
#if PLATFORM_IOS
		TextList->CanvasOrigin = FVector2f(float(CanvasOrigin.X), float(CanvasOrigin.Y));
#endif
		TextList->ShadowDrop = FMath::Max(1.f, 1.4f * H / 1080.f);
	}
	if (W < 16.f || H < 16.f)
	{
		return;
	}
	S = FMath::Max(H / 1080.f, 0.3f);
	if (FMath::Abs(S - FontScaleBuilt) > 0.01f)
	{
		BuildFonts();
	}

	RefreshBindings();

	AApexRaceGameState* GS = GetRaceState();
	AApexRaceGameMode* GM = GetRaceMode();
	const FApexRacerStanding* Me = GS ? GS->GetPlayerStanding() : nullptr;
	const EApexRacePhase Phase = GetPhase();
	const int32 TotalLaps = GS ? GS->TotalLaps : (GM ? GM->GetTotalLaps() : 3);
	const int32 NumRacers = GS ? FMath::Max(1, GS->Standings.Num()) : 1;
	const float RaceTime = GS ? GS->RaceTime : (GM ? GM->GetRaceTime() : 0.f);
	AApexVehicle* V = BoundVehicle.Get();

	const UApexGameInstance* SessionOwner = UApexGameInstance::Get(this);
	const FApexOnline* Online = SessionOwner && SessionOwner->Online().IsOnlineRace() ? &SessionOwner->Online() : nullptr;
	// Another app came to the front: hold the race. Scripted runs (any -Apex flag) work in the background and go on.
	static const bool bScripted = FCString::Stristr(FCommandLine::Get(), TEXT("-Apex")) != nullptr;
	const bool bActive = FSlateApplication::IsInitialized() && FSlateApplication::Get().IsActive();
	if (!Online && !bScripted && bWasActive && !bActive && !bPauseOpen && !bResultsOpen && Phase != EApexRacePhase::Finished)
	{
		OpenPause();
	}
	bWasActive = bActive;

	UpdateRaceState(Me, Phase, TotalLaps);
	if (Online)
	{
		UpdateOnlinePanel(*Online, Phase, (Me && Me->bFinished) || Online->TimeFor(Online->Slot()) != 0.);
		if (OnlineOverlay.IsValid()) { return; }
	}
	UpdateWrongWay(V, Me, Phase);
	TickDemo(Phase);

	if (bResultsOpen)
	{
		RefreshResults();
		return;  // the results screen covers everything
	}
	// Safety net: the game mode normally calls ShowResults a few seconds after the finish.
	if (!bPauseOpen && Phase == EApexRacePhase::Finished && FinishedSince > 0.0 && Now - FinishedSince > 9.0)
	{
		ShowResults();
		return;
	}

	TriBatch.Reset();

	if (V)
	{
		DrawScreenFlashes(V);
		if (Phase == EApexRacePhase::Racing && !V->IsWrecked() && !(Me && Me->bFinished))
		{
			if (Now - GoTime > 1.0) { DrawRivalTags(V, Me, Online != nullptr); }   // not through the GO!
		}
	}
	DrawPreRace(Phase);
	if (Online) { DrawOnlineStatus(*Online); }
	if (Phase != EApexRacePhase::PreRace)
	{
		// An active rival with no recent pose can change our position on reconnect.
		// Keep the rest of the field visible, including confirmed finishers on the strip.
		bool bKnownPosition = true;
		if (Online)
		{
			for (int32 Slot = 0; Slot < Online->Count(); ++Slot)
			{
				if (Slot != Online->Slot() && Online->TimeFor(Slot) == 0. && !Online->OpponentConnected(Slot))
				{
					bKnownPosition = false;
					break;
				}
			}
		}
		if (bKnownPosition) { DrawPositionBlock(Me, NumRacers, TotalLaps); }
		DrawTimeBlock(Me, RaceTime);
		DrawProgressBar(Me, TotalLaps);
		if (V)
		{
			DrawMinimap(V, Online != nullptr);
			DrawDrivePanel(V);
			DrawDriftAndAir(V);
		}
	}
	DrawPopups();
	DrawMinorPopups();
	DrawBanner();
	DrawHints(V, Phase);
	DrawWrongWay();
	DrawCountdown(Phase);
	if (V)
	{
		DrawWreck(V);
	}
	DrawFinished(Phase, Me);
	if (Phase != EApexRacePhase::Finished && Now - DemoFinishStart < 3.5)
	{
		const double SavedFinish = FinishedSince;
		FinishedSince = DemoFinishStart;
		DrawFinished(EApexRacePhase::Finished, Me);
		FinishedSince = SavedFinish;
	}
	FlushTris();
}

// =================================================================================================
// Primitive helpers
// =================================================================================================

void AApexHUD::AddTri(const FVector2D& PA, const FVector2D& PB, const FVector2D& PC, const FLinearColor& CA, const FLinearColor& CB, const FLinearColor& CC)
{
	FCanvasUVTri& T = TriBatch.AddDefaulted_GetRef();
	T.V0_Pos = PA;
	T.V1_Pos = PB;
	T.V2_Pos = PC;
	T.V0_UV = FVector2D::ZeroVector;
	T.V1_UV = FVector2D::ZeroVector;
	T.V2_UV = FVector2D::ZeroVector;
	T.V0_Color = CA;
	T.V1_Color = CB;
	T.V2_Color = CC;
}

void AApexHUD::AddQuad(const FVector2D& PA, const FVector2D& PB, const FVector2D& PC, const FVector2D& PD, const FLinearColor& Col)
{
	// Canvas triangles have no anti-aliasing, so every slanted panel edge was a staircase. Give each quad a one-pixel
	// coverage ramp: the solid part pulled in half a pixel, a strip to zero alpha half a pixel outside.
	const FVector2D P[4] = { PA, PB, PC, PD };
	FVector2D N[4];
	double Shortest = UE_BIG_NUMBER;
	const double Area = FVector2D::CrossProduct(PC - PA, PD - PB);
	for (int32 i = 0; i < 4; ++i)
	{
		const FVector2D E = P[(i + 1) % 4] - P[i];
		const double Len = E.Size();
		Shortest = FMath::Min(Shortest, Len);
		N[i] = Len > 1e-4 ? FVector2D(E.Y, -E.X) * ((Area >= 0.0 ? 1.0 : -1.0) / Len) : FVector2D::ZeroVector;   // outward
	}
	if (Shortest < 0.75)
	{
		AddTri(PA, PB, PC, Col, Col, Col);
		AddTri(PA, PC, PD, Col, Col, Col);
		return;
	}
	const double In = FMath::Min(0.5, Shortest * 0.25);
	FVector2D Inner[4], Outer[4];
	for (int32 i = 0; i < 4; ++i)
	{
		const FVector2D& N0 = N[(i + 3) % 4];
		const FVector2D& N1 = N[i];
		const FVector2D Miter = (N0 + N1) / FMath::Max(0.35, 1.0 + FVector2D::DotProduct(N0, N1));
		Inner[i] = P[i] - Miter * In;
		Outer[i] = P[i] + Miter * 0.5;
	}
	AddTri(Inner[0], Inner[1], Inner[2], Col, Col, Col);
	AddTri(Inner[0], Inner[2], Inner[3], Col, Col, Col);
	const FLinearColor Clear(Col.R, Col.G, Col.B, 0.f);
	for (int32 i = 0; i < 4; ++i)
	{
		const int32 j = (i + 1) % 4;
		AddQuadGradient(Inner[i], Inner[j], Outer[j], Outer[i], Col, Col, Clear, Clear);
	}
}

void AApexHUD::AddQuadGradient(const FVector2D& PA, const FVector2D& PB, const FVector2D& PC, const FVector2D& PD,
	const FLinearColor& CA, const FLinearColor& CB, const FLinearColor& CC, const FLinearColor& CD)
{
	AddTri(PA, PB, PC, CA, CB, CC);
	AddTri(PA, PC, PD, CA, CC, CD);
}

void AApexHUD::AddRect(float X, float Y, float RW, float RH, const FLinearColor& Col)
{
	if (RW <= 0.f || RH <= 0.f || Col.A <= 0.002f)
	{
		return;
	}
	AddQuad(FVector2D(X, Y), FVector2D(X + RW, Y), FVector2D(X + RW, Y + RH), FVector2D(X, Y + RH), Col);
}

void AApexHUD::AddSkewRect(float X, float Y, float RW, float RH, float Skew, const FLinearColor& Col)
{
	if (RW <= 0.f || RH <= 0.f || Col.A <= 0.002f)
	{
		return;
	}
	// Top edge pushed right: the HUD leans forward like the type.
	AddQuad(FVector2D(X + Skew, Y), FVector2D(X + RW + Skew, Y), FVector2D(X + RW, Y + RH), FVector2D(X, Y + RH), Col);
}

void AApexHUD::AddLine(const FVector2D& PA, const FVector2D& PB, float Thickness, const FLinearColor& Col)
{
	FVector2D Dir = PB - PA;
	const double Len = Dir.Size();
	if (Len < 0.01)
	{
		return;
	}
	Dir /= Len;
	const float Half = Thickness * 0.5f;
	const FVector2D N(-Dir.Y * Half, Dir.X * Half);
	const FVector2D E = Dir * Half;  // extend the caps so polylines join without gaps
	AddQuad(PA - E + N, PB + E + N, PB + E - N, PA - E - N, Col);
}

void AApexHUD::AddArc(const FVector2D& Center, float InnerR, float OuterR, float StartDeg, float EndDeg, int32 Segments, const FLinearColor& ColA, const FLinearColor& ColB)
{
	Segments = FMath::Clamp(Segments, 1, 128);
	const float Step = (EndDeg - StartDeg) / float(Segments);
	float A0 = FMath::DegreesToRadians(StartDeg);
	FVector2D D0(FMath::Cos(A0), FMath::Sin(A0));
	for (int32 i = 0; i < Segments; ++i)
	{
		const float A1 = FMath::DegreesToRadians(StartDeg + Step * float(i + 1));
		const FVector2D D1(FMath::Cos(A1), FMath::Sin(A1));
		const FLinearColor C0 = FLinearColor::LerpUsingHSV(ColA, ColB, float(i) / float(Segments));
		const FLinearColor C1 = FLinearColor::LerpUsingHSV(ColA, ColB, float(i + 1) / float(Segments));
		// Same one-pixel ramp on the two round edges.
		const float R0 = InnerR > 0.5f ? InnerR + 0.5f : InnerR;
		const float R1 = FMath::Max(OuterR - 0.5f, R0);
		const FLinearColor Z0 = WithA(C0, 0.f);
		const FLinearColor Z1 = WithA(C1, 0.f);
		AddQuadGradient(Center + D0 * R0, Center + D0 * R1, Center + D1 * R1, Center + D1 * R0, C0, C0, C1, C1);
		AddQuadGradient(Center + D0 * R1, Center + D0 * (OuterR + 0.5f), Center + D1 * (OuterR + 0.5f), Center + D1 * R1, C0, Z0, Z1, C1);
		if (InnerR > 0.5f)
		{
			AddQuadGradient(Center + D0 * (InnerR - 0.5f), Center + D0 * R0, Center + D1 * R0, Center + D1 * (InnerR - 0.5f), Z0, C0, C1, Z1);
		}
		D0 = D1;
	}
}

void AApexHUD::AddDisc(const FVector2D& Center, float Radius, int32 Segments, const FLinearColor& Col)
{
	Segments = FMath::Clamp(Segments, 6, 96);
	FVector2D Prev(Center.X + Radius, Center.Y);
	for (int32 i = 1; i <= Segments; ++i)
	{
		const float Ang = 2.f * PI * float(i) / float(Segments);
		const FVector2D Next(Center.X + FMath::Cos(Ang) * Radius, Center.Y + FMath::Sin(Ang) * Radius);
		AddTri(Center, Prev, Next, Col, Col, Col);
		Prev = Next;
	}
}

void AApexHUD::AddEdgeGlow(float T, const FLinearColor& Col)
{
	if (Col.A <= 0.002f)
	{
		return;
	}
	const FLinearColor Clear = WithA(Col, 0.f);
	AddQuadGradient(FVector2D(0, 0), FVector2D(W, 0), FVector2D(W - T, T), FVector2D(T, T), Col, Col, Clear, Clear);
	AddQuadGradient(FVector2D(0, H), FVector2D(T, H - T), FVector2D(W - T, H - T), FVector2D(W, H), Col, Clear, Clear, Col);
	AddQuadGradient(FVector2D(0, 0), FVector2D(T, T), FVector2D(T, H - T), FVector2D(0, H), Col, Clear, Clear, Col);
	AddQuadGradient(FVector2D(W, 0), FVector2D(W, H), FVector2D(W - T, H - T), FVector2D(W - T, T), Col, Col, Clear, Clear);
}

void AApexHUD::FlushTris(ESimpleElementBlendMode Blend)
{
	if (TriBatch.Num() == 0)
	{
		return;
	}
	if (Canvas)
	{
		// FCanvasTriangleItem copies the list; our TriBatch keeps its capacity across frames.
		FCanvasTriangleItem Item(TriBatch, GWhiteTexture); // UE-API-CHECK: GWhiteTexture declared in RenderUtils.h
		Item.BlendMode = Blend;
		Canvas->DrawItem(Item);
	}
	TriBatch.Reset();
}

bool AApexHUD::HasTex(int32 Id) const
{
	return Id >= 0 && Id < TexNum && Kit[Id] && Kit[Id]->GetResource();
}

FVector2D AApexHUD::TexSize(int32 Id, float Scale) const
{
	if (Id < 0 || Id >= TexNum || !Kit[Id])
	{
		return FVector2D::ZeroVector;
	}
	return FVector2D(float(Kit[Id]->GetSizeX()), float(Kit[Id]->GetSizeY())) * (0.5f * S * Scale);
}

void AApexHUD::DrawTexCentered(int32 Id, const FVector2D& Center, float Scale, const FLinearColor& Tint, float RotDeg)
{
	if (!Canvas || !HasTex(Id) || Tint.A <= 0.004f || Scale <= 0.001f)
	{
		return;
	}
	const FVector2D Size = TexSize(Id, Scale);
	FCanvasTileItem Item(Center - Size * 0.5, Kit[Id]->GetResource(), Size, Tint);
	Item.BlendMode = SE_BLEND_Translucent;
	if (!FMath::IsNearlyZero(RotDeg))
	{
		Item.Rotation = FRotator(0.f, RotDeg, 0.f);
		Item.PivotPoint = FVector2D(0.5, 0.5);
	}
	Canvas->DrawItem(Item);
}

void AApexHUD::DrawTexRect(int32 Id, float X, float Y, float RW, float RH, const FVector2D& UV0, const FVector2D& UV1, const FLinearColor& Tint)
{
	if (!Canvas || !HasTex(Id) || Tint.A <= 0.004f || RW <= 0.5f || RH <= 0.5f)
	{
		return;
	}
	FCanvasTileItem Item(FVector2D(X, Y), Kit[Id]->GetResource(), FVector2D(RW, RH), UV0, UV1, Tint);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

FVector2D AApexHUD::MeasureText(const FText& Text, int32 Font) const
{
	const FApexHudFont& F = Fonts[FMath::Clamp(Font, 0, FontNum - 1)];
	if (FSlateApplication::IsInitialized())
	{
		if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
		{
			const FVector2D Sz(Renderer->GetFontMeasureService()->Measure(Text.ToString(), F.Info));
			return FVector2D(Sz.X, F.Height);
		}
	}
	return FVector2D(double(Text.ToString().Len()) * F.Advance['M'] * 0.8, F.Height);
}

void AApexHUD::DrawTextAt(const FText& Text, int32 Font, float X, float Y, const FLinearColor& Color, float AlignX, float AlignY, float Scale, bool bShadow)
{
	if (!Canvas || Color.A <= 0.004f || Text.IsEmpty())
	{
		return;
	}
	const FApexHudFont& F = Fonts[FMath::Clamp(Font, 0, FontNum - 1)];
	const FVector2D Size = MeasureText(Text, Font) * Scale;
	AddTextRun(Text.ToString(), F, X - float(Size.X) * AlignX, Y - float(Size.Y) * AlignY, Size / FMath::Max(Scale, 0.01f), Color, Scale, bShadow);
}

void AApexHUD::AddTextRun(const FString& Text, const FApexHudFont& F, float X, float Y, const FVector2D& Size, const FLinearColor& Color, float Scale, bool bShadow)
{
	if (!TextList.IsValid())
	{
		return;
	}
	FApexHudTextRun& R = TextList->Add();
	R.Text = Text;
	R.Font = &F.Info;
	R.ShadowFont = &F.Shadow;
	R.Pos = FVector2f(X, Y);
	R.Size = FVector2f(Size);
	R.Scale = Scale;
	R.Color = Color;
	R.bShadow = bShadow;
}

float AApexHUD::MeasureAscii(const TCHAR* Text, int32 Font, float Scale) const
{
	const FApexHudFont& F = Fonts[FMath::Clamp(Font, 0, FontNum - 1)];
	float Width = 0.f;
	for (const TCHAR* P = Text; *P; ++P)
	{
		const int32 C = int32(*P);
		if (C < 32 || C > 126)
		{
			continue;
		}
		Width += (C >= '0' && C <= '9') ? F.DigitAdvance : F.Advance[C];
	}
	return Width * Scale;
}

float AApexHUD::DrawAscii(const TCHAR* Text, int32 Font, float X, float Y, const FLinearColor& Color, float AlignX, float AlignY, float Scale, bool bShadow)
{
	if (!Canvas || !Text || Color.A <= 0.004f || !TextList.IsValid())
	{
		return 0.f;
	}
	const FApexHudFont& F = Fonts[FMath::Clamp(Font, 0, FontNum - 1)];
	const float TotalW = MeasureAscii(Text, Font, Scale);
	float PX = X - TotalW * AlignX;
	const float PY = Y - F.Height * Scale * AlignY;
	for (const TCHAR* P = Text; *P; ++P)
	{
		const int32 C = int32(*P);
		if (C < 32 || C > 126)
		{
			continue;
		}
		const bool bDigit = (C >= '0' && C <= '9');
		const float Adv = (bDigit ? F.DigitAdvance : F.Advance[C]) * Scale;
		if (C != ' ')
		{
			// Tabular digits: centre each glyph in a fixed cell so numbers never jitter.
			const float Off = bDigit ? (Adv - F.Advance[C] * Scale) * 0.5f : 0.f;
			const TCHAR Glyph[2] = { *P, 0 };
			FApexHudTextRun& R = TextList->Add();
			R.Text = Glyph;   // the run keeps its string buffer from frame to frame
			R.Font = &F.Info;
			R.ShadowFont = &F.Shadow;
			R.Pos = FVector2f(PX + Off, PY);
			R.Size = FVector2f(F.Advance[C], F.Height);
			R.Scale = Scale;
			R.Color = Color;
			R.bShadow = bShadow;
		}
		PX += Adv;
	}
	return TotalW;
}

// =================================================================================================
// Draw passes
// =================================================================================================

void AApexHUD::DrawScreenFlashes(AApexVehicle* V)
{
	const EApexNitroTier Tier = V->GetNitroTier();
	if (Tier != LastTier)
	{
		if (Tier == EApexNitroTier::Shockwave && Now - ShockTime > 0.5)
		{
			ShockTime = Now;
		}
		else if (Tier == EApexNitroTier::Perfect)
		{
			PerfectFlashTime = Now;
		}
		LastTier = Tier;
	}

	const float TT = float(Now - TakedownFlashTime);
	if (TT >= 0.f && TT < 0.45f)
	{
		AddEdgeGlow(Sy(190), WithA(ApexUI::Magenta, 0.4f * (1.f - TT / 0.45f)));
	}
	const float PT = float(Now - PerfectFlashTime);
	if (PT >= 0.f && PT < 0.4f)
	{
		AddEdgeGlow(Sy(140), WithA(ApexUI::NitroBlue, 0.22f * (1.f - PT / 0.4f)));
	}

	// Shockwave: a short magenta edge. The pulse itself happens in the world, not on the glass.
	const float ST = float(Now - ShockTime);
	if (ST >= 0.f && ST < 0.45f)
	{
		AddEdgeGlow(Sy(110), WithA(ApexUI::Magenta, 0.12f * FMath::Square(1.f - ST / 0.45f)));
	}
	FlushTris();
}

void AApexHUD::DrawPreRace(EApexRacePhase Phase)
{
	float Amt = 0.f;
	const float Since = float(Now - PhaseStartTime);
	if (Phase == EApexRacePhase::PreRace)
	{
		Amt = ApexUI::EaseOutCubic(Since / 0.5f);
	}
	else if (Phase == EApexRacePhase::Countdown)
	{
		Amt = 1.f - ApexUI::EaseOutCubic(Since / 0.45f);
	}
	if (Amt <= 0.01f)
	{
		return;
	}
	if (PreRaceTitle.IsEmpty())
	{
		const UApexGameInstance* GI = UApexGameInstance::Get(this);
		const FApexTrackInfo& Info = ApexCatalog::GetTrack(GI ? GI->GetSelectedTrack() : NAME_None);
		const AApexRaceGameState* GS = GetRaceState();
		const int32 Laps = GS ? GS->TotalLaps : (GI ? GI->GetLapCount() : Info.DefaultLaps);
		const int32 Racers = GS ? GS->Standings.Num() : (GI ? GI->NumOpponents + 1 : 8);
		PreRaceTitle = Info.DisplayName;
		PreRaceSub = FText::Format(LOCTEXT("PreRaceSub", "{0}  ·  {1} RACERS  ·  GET READY"), ApexUI::Laps(Laps), FText::AsNumber(Racers));
		MapColor = Info.ThemeColor;
	}

	const float Bar = Sy(118) * Amt;
	AddRect(0.f, 0.f, W, Bar, FLinearColor(0.001f, 0.001f, 0.006f, 1.f));
	AddRect(0.f, H - Bar, W, Bar, FLinearColor(0.001f, 0.001f, 0.006f, 1.f));
	AddRect(0.f, Bar - Sy(2), W * Amt, Sy(2), WithA(ApexUI::Magenta, 0.9f));
	AddRect(W * (1.f - Amt), H - Bar, W * Amt, Sy(2), WithA(MapColor, 0.9f));
	FlushTris();

	const float TitleX = Sx(96) - (1.f - Amt) * Sx(200);
	DrawTextAt(PreRaceTitle, FontBanner, TitleX, H - Bar * 0.5f, WithA(FLinearColor::White, Amt), 0.f, 0.5f);
	const FVector2D TitleSize = MeasureText(PreRaceTitle, FontBanner);
	DrawTextAt(PreRaceSub, FontSmall, TitleX + float(TitleSize.X) + Sx(28), H - Bar * 0.5f, WithA(MapColor, Amt), 0.f, 0.5f);
}

void AApexHUD::DrawPositionBlock(const FApexRacerStanding* Me, int32 NumRacers, int32 TotalLaps)
{
	if (!Me)
	{
		return;
	}
	const int32 Laps = FMath::Max(1, TotalLaps);
	const int32 LapNow = FMath::Clamp(Me->Lap + 1, 1, Laps);
	TCHAR Buf[16];
	if (HasTex(TexPosBlank) && HasTex(TexLapFrame))
	{
		// Kit badge: pre-baked "1ST PLACE" .. "8TH PLACE", punched and flashed when the place changes.
		const float PT = float(Now - PositionChangeTime);
		const bool bRecent = PT >= 0.f && PT < 0.9f;
		const float Punch = bRecent ? 1.f + 0.28f * FMath::Exp(-PT * 7.f) * FMath::Cos(PT * 18.f) : 1.f;
		const int32 Pos = FMath::Max(1, Me->Position);
		const FVector2D BadgeC(SafeLeft + Sx(116), SafeTop + Sy(74));
		constexpr float KitScale = 0.76f;
		if (bRecent)
		{
			// Coloured burst behind the badge: green for a gained place, red for a lost one.
			const FLinearColor Burst = bPositionImproved ? ApexUI::Success : ApexUI::Danger;
			const float K = 1.f - Saturate(PT / 0.6f);
			AddArc(BadgeC + FVector2D(Sx(4), 0.f), Sx(46) + PT * Sx(26), Sx(48) + PT * Sx(27), 0.f, 360.f, 48, Premul(Burst, 0.35f * K), Premul(Burst, 0.35f * K));
			FlushTris(SE_BLEND_Additive);
		}
		if (Pos <= 8 && HasTex(TexPos1 + Pos - 1))
		{
			DrawTexCentered(TexPos1 + Pos - 1, BadgeC, KitScale * Punch, FLinearColor::White);
		}
		else
		{
			DrawTexCentered(TexPosBlank, BadgeC, KitScale * Punch, FLinearColor::White);
			FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), Pos);
			DrawAscii(Buf, FontPosition, float(BadgeC.X) - Sx(23), float(BadgeC.Y) - Sy(3), FLinearColor::White, 0.5f, 0.5f, KitScale * Punch);
		}
		if (bRecent)
		{
			// Brief white-hot flash on the badge itself.
			const float Flash = FMath::Exp(-PT * 9.f);
			DrawTexCentered(Pos <= 8 ? TexPos1 + Pos - 1 : TexPosBlank, BadgeC, KitScale * Punch, FLinearColor(1.f, 1.f, 1.f, 0.6f * Flash));
		}
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("/%d"), NumRacers);
		AddSkewRect(SafeLeft + Sx(200), SafeTop + Sy(84), Sx(46), Sy(32), Sx(6), WithA(ApexUI::HudNight, 0.62f));
		FlushTris();
		DrawAscii(Buf, FontTag, SafeLeft + Sx(212), SafeTop + Sy(100), ApexUI::TextDim, 0.f, 0.5f);

		// Lap frame (baked LAP label); value cell holds "2/3". Final lap glows magenta.
		const FVector2D LapC(SafeLeft + Sx(141), SafeTop + Sy(150));
		DrawTexCentered(TexLapFrame, LapC, KitScale, FLinearColor::White);
		const bool bFinalLap = Laps > 1 && LapNow == Laps;
		const FLinearColor LapCol = bFinalLap ? FLinearColor::LerpUsingHSV(ApexUI::HudMagenta, FLinearColor::White, ApexUI::Pulse(Now, 1.5f, 0.f, 0.4f)) : FLinearColor::White;
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), LapNow);
		const float ValueX = SafeLeft + Sx(131);
		const float ValueY = SafeTop + Sy(151);
		const float NumW = DrawAscii(Buf, FontPopup, ValueX, ValueY, LapCol, 0.f, 0.5f);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("/%d"), Laps);
		DrawAscii(Buf, FontTag, ValueX + NumW + Sx(3), ValueY + Sy(4), ApexUI::TextDim, 0.f, 0.5f);
		if (bFinalLap && !Me->bFinished)
		{
			AddSkewRect(SafeLeft + Sx(226), SafeTop + Sy(134), Sx(20) + float(MeasureText(Str.FinalLap, FontSmall).X), Sy(32), Sx(6), WithA(ApexUI::HudNight, 0.62f));
			FlushTris();
			DrawTextAt(Str.FinalLap, FontSmall, SafeLeft + Sx(236), SafeTop + Sy(150), WithA(ApexUI::HudMagenta, ApexUI::Pulse(Now, 1.5f, 0.6f, 1.f)), 0.f, 0.5f);
		}
		return;
	}

	const float X0 = SafeLeft + Sx(40);
	const float Y0 = SafeTop + Sy(34);
	AddSkewRect(X0, Y0, Sx(270), Sy(132), Sx(16), WithA(ApexUI::PanelNavy, 0.6f));
	AddSkewRect(X0 - Sx(12), Y0, Sx(6), Sy(132), Sx(16), ApexUI::Magenta);
	AddSkewRect(X0, Y0 + Sy(142), Sx(200), Sy(60), Sx(8), WithA(ApexUI::PanelNavy, 0.6f));
	AddSkewRect(X0 - Sx(12), Y0 + Sy(142), Sx(6), Sy(60), Sx(8), ApexUI::Cyan);
	FlushTris();

	DrawTextAt(Str.Position, FontTiny, X0 + Sx(26), Y0 + Sy(10), ApexUI::Cyan, 0.f, 0.f, 1.f, false);

	// Position number punches green when you gain a place, red when you lose one.
	const float PT = float(Now - PositionChangeTime);
	float Punch = 1.f;
	FLinearColor PosColor = FLinearColor::White;
	if (PT >= 0.f && PT < 0.9f)
	{
		Punch = 1.f + 0.35f * FMath::Exp(-PT * 7.f);
		PosColor = FLinearColor::LerpUsingHSV(bPositionImproved ? ApexUI::Success : ApexUI::Danger, FLinearColor::White, Saturate(PT / 0.9f));
	}
	if (Me->Position == 1)
	{
		PosColor = FLinearColor::LerpUsingHSV(PosColor, ApexUI::Gold, 0.6f);
	}
	FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), FMath::Max(1, Me->Position));
	const float NumX = X0 + Sx(22);
	const float NumY = Y0 + Sy(76);
	const float NumW = DrawAscii(Buf, FontPosition, NumX, NumY, PosColor, 0.f, 0.5f, Punch);
	FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("/%d"), NumRacers);
	DrawAscii(Buf, FontMedium, NumX + NumW + Sx(6), NumY + Sy(14), ApexUI::TextDim, 0.f, 0.5f);

	DrawTextAt(Str.Lap, FontTiny, X0 + Sx(22), Y0 + Sy(150), ApexUI::Cyan, 0.f, 0.f, 1.f, false);
	FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d/%d"), FMath::Clamp(Me->Lap + 1, 1, FMath::Max(1, TotalLaps)), FMath::Max(1, TotalLaps));
	DrawAscii(Buf, FontMedium, X0 + Sx(22), Y0 + Sy(180), FLinearColor::White, 0.f, 0.5f);
}

void AApexHUD::DrawTimeBlock(const FApexRacerStanding* Me, float RaceTime)
{
	// Night-glass plate leaning with the kit art: soft fade on the left, cyan hairlines, magenta tab.
	const float RX = W - SafeRight - Sx(Margin);
	const float PW = Sx(286);
	const float LX = RX - PW;
	const float Y0 = SafeTop + Sy(28);
	const float PH = Sy(88);
	const float Skew = Sx(16);
	// Dark enough to read over a lit shop sign, gone within a hand's width to the left.
	const FLinearColor Deep = WithA(ApexUI::HudNight, 0.8f);
	const FLinearColor Clear = WithA(ApexUI::HudNight, 0.f);
	const float FX0 = LX - Sx(64), FX1 = LX + Sx(26);
	AddQuadGradient(FVector2D(FX0 + Skew, Y0), FVector2D(FX1 + Skew, Y0), FVector2D(FX1, Y0 + PH), FVector2D(FX0, Y0 + PH), Clear, Deep, Deep, Clear);
	AddQuad(FVector2D(FX1 + Skew, Y0), FVector2D(RX, Y0), FVector2D(RX, Y0 + PH), FVector2D(FX1, Y0 + PH), Deep);
	AddQuadGradient(FVector2D(LX + Sx(60) + Skew, Y0), FVector2D(RX, Y0), FVector2D(RX, Y0 + Sy(2)), FVector2D(LX + Sx(60) + Skew, Y0 + Sy(2)),
		WithA(ApexUI::HudCyan, 0.f), ApexUI::HudCyan, ApexUI::HudCyan, WithA(ApexUI::HudCyan, 0.f));
	AddQuadGradient(FVector2D(LX + Sx(100), Y0 + PH - Sy(2)), FVector2D(RX, Y0 + PH - Sy(2)), FVector2D(RX, Y0 + PH), FVector2D(LX + Sx(100), Y0 + PH),
		WithA(ApexUI::HudCyan, 0.f), WithA(ApexUI::HudCyan, 0.6f), WithA(ApexUI::HudCyan, 0.6f), WithA(ApexUI::HudCyan, 0.f));
	AddRect(RX - Sx(4), Y0, Sx(4), PH, ApexUI::HudCyan);
	FlushTris();

	TCHAR Buf[32];
	const float ValueX = RX - Sx(20);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), FMath::Max(RaceTime, 0.0001f));   // zeros on the grid, not dashes
	const float TimeW = DrawAscii(Buf, FontTime, ValueX, Y0 + Sy(31), FLinearColor::White, 1.f, 0.5f, 0.86f);
	DrawTextAt(Str.Time, FontTiny, ValueX - TimeW - Sx(12), Y0 + Sy(35), ApexUI::HudCyan, 1.f, 0.5f, 1.f, false);

	float LapTime = 0.f;
	float Best = 0.f;
	if (Me)
	{
		LapTime = Me->bFinished ? 0.f : FMath::Max(0.f, RaceTime - Me->CurrentLapStart);
		Best = Me->BestLap;
	}
	// Second row: this lap, and the lap to beat (this race's best, before that the saved one). With neither, only the lap.
	const bool bRaceBest = Best > 0.f;
	Best = bRaceBest ? Best : SavedBestLap;
	const float RowY = Y0 + Sy(68);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), FMath::Max(LapTime, 0.0001f));
	if (Best > 0.f)
	{
		DrawTextAt(Str.LapTime, FontTiny, LX + Sx(12), RowY, ApexUI::TextDim, 0.f, 0.5f, 1.f, false);
		DrawAscii(Buf, FontSmall, LX + Sx(50), RowY, FLinearColor::White, 0.f, 0.5f);
		DrawTextAt(Str.Best, FontTiny, LX + Sx(150), RowY, ApexUI::TextDim, 0.f, 0.5f, 1.f, false);
		ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), Best);
		DrawAscii(Buf, FontSmall, ValueX, RowY, bRaceBest ? ApexUI::HudAmber : ApexUI::TextDim, 1.f, 0.5f);
	}
	else
	{
		const float LapW = DrawAscii(Buf, FontSmall, ValueX, RowY, FLinearColor::White, 1.f, 0.5f);
		DrawTextAt(Str.LapTime, FontTiny, ValueX - LapW - Sx(12), RowY, ApexUI::TextDim, 1.f, 0.5f, 1.f, false);
	}
}

void AApexHUD::DrawProgressBar(const FApexRacerStanding* Me, int32 TotalLaps)
{
	// Whole-race progress strip, top centre: lap dividers, every rival as a pip in its paint, the leader ringed in
	// gold, and the player as a cyan chevron riding the fill.
	const AApexRaceGameState* GS = GetRaceState();
	if (!Me || !GS || GS->Standings.Num() == 0)
	{
		return;
	}
	if (ProgressLapLength < 1000.f)
	{
		if (AApexTrack* Track = AApexTrack::Get(this))
		{
			ProgressLapLength = Track->GetLapLength();
		}
		if (ProgressLapLength < 1000.f)
		{
			return;
		}
	}
	const int32 Laps = FMath::Max(1, TotalLaps);
	const float Total = ProgressLapLength * float(Laps);
	const float BarW = Sx(520);
	const float X0 = (W + SafeLeft - SafeRight) * 0.5f - BarW * 0.5f;
	const float Y = SafeTop + Sy(46);
	const float BH = Sy(6);
	const float Skew = Sx(4);
	auto Frac = [Total](const FApexRacerStanding& St) { return St.bFinished ? 1.f : FMath::Clamp(St.TotalProgress / Total, 0.f, 1.f); };

	AddSkewRect(X0 - Sx(6), Y - Sy(5), BarW + Sx(12), BH + Sy(10), Skew, WithA(ApexUI::HudNight, 0.7f));
	AddSkewRect(X0, Y, BarW, BH, Skew, FLinearColor(0.04f, 0.06f, 0.14f, 0.9f));
	const float MyF = Frac(*Me);
	AddQuadGradient(FVector2D(X0 + Skew, Y), FVector2D(X0 + Skew + BarW * MyF, Y), FVector2D(X0 + BarW * MyF, Y + BH), FVector2D(X0, Y + BH),
		WithA(ApexUI::HudCyan, 0.5f), ApexUI::HudCyan, ApexUI::HudCyan, WithA(ApexUI::HudCyan, 0.5f));
	for (int32 L = 1; L < Laps; ++L)
	{
		const float LXp = X0 + BarW * float(L) / float(Laps);
		AddRect(LXp - Sx(1), Y - Sy(4), Sx(2), BH + Sy(8), WithA(FLinearColor::White, 0.55f));
	}
	// Chequered finish cap.
	for (int32 Row = 0; Row < 3; ++Row)
	{
		for (int32 Col = 0; Col < 2; ++Col)
		{
			const FLinearColor C = ((Row + Col) & 1) ? FLinearColor(0.f, 0.f, 0.f, 0.9f) : FLinearColor::White;
			AddRect(X0 + BarW + Sx(8) + float(Col) * Sx(5), Y - Sy(4.5f) + float(Row) * Sy(5), Sx(5), Sy(5), C);
		}
	}
	// Rivals (draw the leader last so its ring sits on top).
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		for (const FApexRacerStanding& St : GS->Standings)
		{
			const AApexVehicle* Other = St.Vehicle.Get();
			if (St.bIsPlayer || St.bOnlineStale || !Other)
			{
				continue;
			}
			const bool bLeader = St.Position == 1;
			if (bLeader != (Pass == 1))
			{
				continue;
			}
			const FVector2D P(X0 + BarW * Frac(St) + Skew * 0.5f, Y + BH * 0.5f);
			if (bLeader)
			{
				AddDisc(P, Sx(8), 16, ApexUI::Gold);
			}
			AddDisc(P, Sx(6), 14, FLinearColor(0.f, 0.f, 0.02f, 0.95f));
			AddDisc(P, Sx(4.5f), 14, FLinearColor::LerpUsingHSV(Other->GetPaint(), FLinearColor::White, 0.2f));
		}
	}
	// Player chevron.
	{
		const FVector2D P(X0 + BarW * MyF + Skew * 0.5f, Y + BH * 0.5f);
		const FLinearColor Out(0.f, 0.f, 0.02f, 0.95f);
		AddTri(P + FVector2D(0, -Sy(14)), P + FVector2D(Sx(11), Sy(12)), P + FVector2D(-Sx(11), Sy(12)), Out, Out, Out);
		AddTri(P + FVector2D(0, -Sy(10)), P + FVector2D(Sx(7.5f), Sy(9)), P + FVector2D(-Sx(7.5f), Sy(9)), ApexUI::HudCyan, FLinearColor::White, ApexUI::HudCyan);
	}
	FlushTris();
}

void AApexHUD::DrawMinimap(AApexVehicle* V, bool bOnline)
{
	// The road around the car, heading up, under the lap counter: a line with a dark edge, nothing behind it. It fades out
	// towards its rim, and the car sits below the middle, so most of it shows what is coming.
	if (!bMapBuilt || MapPoints.Num() < 3)
	{
		return;
	}
	const FVector2D C(SafeLeft + Sx(Margin + 100.f), SafeTop + Sy(304));
	const float R = Sx(104);
	const FVector2D Me(C.X, C.Y + R * 0.38f);
	// Zoom out with speed so you can see what is coming.
	const float SpeedFrac = Saturate(V->GetSpeedKmh() / FMath::Max(V->GetTopSpeedKmh(), 100.f));
	MapZoom = FMath::FInterpTo(MapZoom, FMath::Lerp(34000.f, 62000.f, SpeedFrac), Dt, 1.5f);
	const float K = R / MapZoom;

	const FVector Loc = V->GetActorLocation();
	const float Yaw = FMath::DegreesToRadians(float(V->GetActorRotation().Yaw));
	const FVector2D Fwd(FMath::Cos(Yaw), FMath::Sin(Yaw));
	const FVector2D Right(-Fwd.Y, Fwd.X);
	const FVector2D Origin(Loc.X, Loc.Y);
	const FVector2D Shift = Me - C;
	const int32 N = MapPoints.Num();
	if (MapScratch.Num() != N)
	{
		MapScratch.SetNumUninitialized(N);
	}
	// Relative to the map's centre: world right -> screen right, world forward -> screen up.
	for (int32 i = 0; i < N; ++i)
	{
		const FVector2D D = MapPoints[i] - Origin;
		MapScratch[i] = Shift + FVector2D(FVector2D::DotProduct(D, Right) * K, -FVector2D::DotProduct(D, Fwd) * K);
	}
	auto Fade = [R](const FVector2D& P) { return 1.f - FMath::SmoothStep(0.62f, 1.f, float(P.Size()) / R); };

	// Its own glass: the line drowned in every lit sign it passed over, and a shade without an edge read as a stain on the tunnel wall.
	if (CVarHudGlass.GetValueOnGameThread() != 0)
	{
		constexpr int32 Seg = 64;
		const FLinearColor In = WithA(ApexUI::HudNight, 0.8f), Mid = WithA(ApexUI::HudNight, 0.8f), Off = WithA(ApexUI::HudNight, 0.f);
		const FLinearColor Rim = WithA(ApexUI::HudCyan, 0.5f), RimOff = WithA(ApexUI::HudCyan, 0.f);
		const float Px = FMath::Max(Sx(1.2f), 1.f);
		FVector2D PrevU(1.0, 0.0);
		for (int32 i = 1; i <= Seg; ++i)
		{
			const float Ang = 2.f * PI * float(i) / float(Seg);
			const FVector2D U(FMath::Cos(Ang), FMath::Sin(Ang));
			AddTri(C, C + PrevU * R, C + U * R, In, Mid, Mid);
			AddQuadGradient(C + PrevU * R, C + U * R, C + U * (R + Px), C + PrevU * (R + Px), Mid, Mid, Off, Off);
			AddQuadGradient(C + PrevU * (R - Px), C + U * (R - Px), C + U * R, C + PrevU * R, RimOff, RimOff, Rim, Rim);
			AddQuadGradient(C + PrevU * R, C + U * R, C + U * (R + Px), C + PrevU * (R + Px), Rim, Rim, RimOff, RimOff);
			PrevU = U;
		}
	}

	// One ribbon with shared corners: separate line pieces overlap at every point, which shows as rungs where the line is
	// see-through. Four rails across it: a one-pixel soft edge, the body, a one-pixel soft edge.
	const FLinearColor Road = FLinearColor::LerpUsingHSV(MapColor, FLinearColor::White, 0.72f);
	auto Mitre = [this, N](int32 i)
	{
		const FVector2D In = (MapScratch[i] - MapScratch[(i + N - 1) % N]).GetSafeNormal();
		const FVector2D Out = (MapScratch[(i + 1) % N] - MapScratch[i]).GetSafeNormal();
		const FVector2D T = (In + Out).GetSafeNormal();
		const double Stretch = 1.0 / FMath::Max(0.6, FVector2D::DotProduct(T, Out));
		return FVector2D(-T.Y, T.X) * Stretch;
	};
	// The shortcuts first, thinner and in cyan: a way worth knowing, and without it the rivals on one drove across nothing.
	for (const TArray<FVector2D>& Cut : MapCuts)
	{
		FVector2D Last(0.0, 0.0), LastN(0.0, 0.0);
		for (int32 i = 0; i < Cut.Num(); ++i)
		{
			const FVector2D D = Cut[i] - Origin, E = Cut[FMath::Min(i + 1, Cut.Num() - 1)] - Cut[FMath::Max(i - 1, 0)];
			const FVector2D Pt = Shift + FVector2D(FVector2D::DotProduct(D, Right) * K, -FVector2D::DotProduct(D, Fwd) * K);
			const FVector2D Dir = FVector2D(FVector2D::DotProduct(E, Right), -FVector2D::DotProduct(E, Fwd)).GetSafeNormal();
			const FVector2D Nm(-Dir.Y, Dir.X);
			const float FA = Fade(Last), FB = Fade(Pt);
			if (i > 0 && (FA > 0.f || FB > 0.f))
			{
				const FLinearColor CA = WithA(ApexUI::HudCyan, 0.75f * FA), CB = WithA(ApexUI::HudCyan, 0.75f * FB), Z = WithA(ApexUI::HudCyan, 0.f);
				const float In = Sx(1.1f), Out = In + 1.f;
				const FVector2D A = C + Last, B = C + Pt;
				AddQuadGradient(A + LastN * Out, B + Nm * Out, B + Nm * In, A + LastN * In, Z, Z, CB, CA);
				AddQuadGradient(A + LastN * In, B + Nm * In, B - Nm * In, A - LastN * In, CA, CB, CB, CA);
				AddQuadGradient(A - LastN * In, B - Nm * In, B - Nm * Out, A - LastN * Out, CA, CB, Z, Z);
			}
			Last = Pt;
			LastN = Nm;
		}
	}
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const float Half = Pass == 0 ? Sx(4.6f) : Sx(2.6f);
		const FLinearColor Col = Pass == 0 ? FLinearColor(0.f, 0.f, 0.01f, 0.8f) : Road;
		for (int32 i = 0; i < N; ++i)
		{
			const int32 j = (i + 1) % N;
			const FVector2D PA = MapScratch[i];
			const FVector2D PB = MapScratch[j];
			const float FA = Fade(PA);
			const float FB = Fade(PB);
			if (FA <= 0.f && FB <= 0.f)
			{
				continue;
			}
			const FVector2D NA = Mitre(i);
			const FVector2D NB = Mitre(j);
			const FLinearColor CA = WithA(Col, Col.A * FA);
			const FLinearColor CB = WithA(Col, Col.A * FB);
			const FLinearColor ZA = WithA(Col, 0.f);
			const FVector2D A = C + PA;
			const FVector2D B = C + PB;
			const float O = Half + 0.5f;
			const float I = Half - 0.5f;
			AddQuadGradient(A + NA * O, B + NB * O, B + NB * I, A + NA * I, ZA, ZA, CB, CA);
			AddQuadGradient(A + NA * I, B + NB * I, B - NB * I, A - NA * I, CA, CB, CB, CA);
			AddQuadGradient(A - NA * I, B - NB * I, B - NB * O, A - NA * O, CA, CB, ZA, ZA);
		}
	}
	// Start / finish marker.
	if (MapScratch[0].SizeSquared() < FMath::Square(R * 0.85f))
	{
		const FVector2D P = C + MapScratch[0];
		AddRect(float(P.X) - Sx(4), float(P.Y) - Sx(4), Sx(8), Sx(8), FLinearColor(0.f, 0.f, 0.f, 0.9f));
		AddRect(float(P.X) - Sx(2.5f), float(P.Y) - Sx(2.5f), Sx(5), Sx(5), FLinearColor::White);
	}

	// Rivals as dots in their paint; the car one place ahead is amber and stays on the rim when it is further away.
	if (const AApexRaceGameState* GS = GetRaceState())
	{
		const FApexRacerStanding* MeSt = GS->GetPlayerStanding();
		const int32 TargetPos = MeSt ? MeSt->Position - 1 : 0;
		for (const FApexRacerStanding& St : GS->Standings)
		{
			const AApexVehicle* Other = St.Vehicle.Get();
			if (!Other || St.bIsPlayer || St.bOnlineStale || Other == V || (bOnline && St.bFinished))
			{
				continue;
			}
			const FVector OL = Other->GetActorLocation();
			const FVector2D D = FVector2D(OL.X, OL.Y) - Origin;
			FVector2D P = Shift + FVector2D(FVector2D::DotProduct(D, Right) * K, -FVector2D::DotProduct(D, Fwd) * K);
			const bool bTarget = TargetPos >= 1 && St.Position == TargetPos;
			float A = Fade(P);
			if (bTarget && P.Size() > R * 0.8f)
			{
				P = P.GetSafeNormal() * (R * 0.8f);
				A = 0.7f;
			}
			if (A < 0.05f)
			{
				continue;
			}
			const float Rad = Sx(bTarget ? 5.f : 4.f);
			AddDisc(C + P, Rad + Sx(1.6f), 14, FLinearColor(0.f, 0.f, 0.f, 0.85f * A));
			AddDisc(C + P, Rad, 14, WithA(bTarget ? ApexUI::HudAmber : FLinearColor::LerpUsingHSV(Other->GetPaint(), FLinearColor::White, 0.35f), A));
		}
	}

	// The player: an arrow, always pointing up.
	const FVector2D Tip(0, -Sx(10)), L(-Sx(6.5f), Sx(7)), Rr(Sx(6.5f), Sx(7)), Notch(0, Sx(3));
	const FLinearColor Outline(0.f, 0.f, 0.f, 0.9f);
	AddTri(Me + Tip * 1.5, Me + Rr * 1.5, Me + Notch * 1.5, Outline, Outline, Outline);
	AddTri(Me + Tip * 1.5, Me + Notch * 1.5, Me + L * 1.5, Outline, Outline, Outline);
	AddTri(Me + Tip, Me + Rr, Me + Notch, ApexUI::HudCyan, FLinearColor::White, FLinearColor::White);
	AddTri(Me + Tip, Me + Notch, Me + L, ApexUI::HudCyan, FLinearColor::White, FLinearColor::White);
	FlushTris();
}

void AApexHUD::DrawDrivePanel(AApexVehicle* V)
{
	// Bottom right, everything about the car in one block, right-aligned: speed (what you glance at most) on top, the rev-style
	// speed strip, then the nitro bar in three charges. The road in the middle of the frame stays free.
	const float Speed = FMath::Max(0.f, V->GetSpeedKmh());
	DisplaySpeed = FMath::FInterpTo(DisplaySpeed, Speed, Dt, 14.f);
	const float Nitro = Saturate(V->GetNitroAmount());
	DisplayNitro = FMath::FInterpTo(DisplayNitro, Nitro, Dt, 10.f);
	const float Tm = float(Now);

	// apex.HUD.Demo: perfect window -> boost -> perfect -> full bar -> shockwave (display only).
	EApexNitroTier Tier = V->GetNitroTier();
	bool bPerfectWin = V->IsPerfectWindowOpen();
	bool bFull = Nitro >= 0.999f;
	const float DemoT = float(Now - DemoNitroStart);
	const int32 Demo = (DemoT >= 0.f && DemoT < 6.f) ? FMath::FloorToInt(DemoT / 1.2f) : -1;
	if (Demo >= 0)
	{
		static const EApexNitroTier DemoTiers[5] = { EApexNitroTier::Off, EApexNitroTier::Normal, EApexNitroTier::Perfect, EApexNitroTier::Off, EApexNitroTier::Shockwave };
		Tier = DemoTiers[FMath::Min(Demo, 4)];
		bPerfectWin = Demo == 0;
		bFull = Demo == 3;
		DisplayNitro = Demo == 3 ? 1.f : (Demo == 4 ? 1.f - (DemoT - 4.8f) / 1.2f * 0.5f : DisplayNitro);
		if (Demo == 4 && Now - ShockTime > 1.5)
		{
			ShockTime = Now;
		}
	}
	const bool bBurn = Tier != EApexNitroTier::Off;
	const int32 Level = FMath::Clamp(FMath::FloorToInt(FMath::Max(Nitro, bFull ? 1.f : 0.f) * 3.f + 0.001f), 0, 3);
	if (Level > LastNitroLevel)
	{
		NitroLevelTime = Now;
	}
	LastNitroLevel = Level;
	FLinearColor Col = ApexUI::HudNitro;
	if (Tier == EApexNitroTier::Perfect) { Col = ApexUI::HudCyan; }
	else if (Tier == EApexNitroTier::Shockwave || (!bBurn && bFull)) { Col = ApexUI::HudMagenta; }

	const float RX = W - SafeRight - Sx(Margin);
	const float PW = Sx(318);
	const float LX = RX - PW;
	// Stack speed under the race clock, clear of the road and the thumb controls.
	const float Bottom = PLATFORM_IOS ? SafeTop + Sy(266) : H - SafeBottom - Sy(Margin);
	const float BarH = Sy(15);
	const float BarY = Bottom - BarH;
	const float TickH = Sy(8);
	const float TickY = BarY - Sy(9) - TickH;
	const float Lean = 0.32f;                      // one slant for every edge in the block

	// Soft shade behind the block only, gone towards the road.
	{
		const float SY0 = TickY - Sy(PLATFORM_IOS ? 95 : 170);
		const float SY1 = PLATFORM_IOS ? Bottom + Sy(12) : H;
		const FVector2D Mid(LX + PW * 0.45f, 0.f);
		const FLinearColor Deep = WithA(ApexUI::HudNight, 0.62f);
		const FLinearColor Clear = WithA(ApexUI::HudNight, 0.f);
		AddQuadGradient(FVector2D(LX - Sx(60), SY0), FVector2D(Mid.X, SY0), FVector2D(Mid.X, SY1), FVector2D(LX - Sx(60), SY1), Clear, Clear, Deep, Clear);
		AddQuadGradient(FVector2D(Mid.X, SY0), FVector2D(W, SY0), FVector2D(W, SY1), FVector2D(Mid.X, SY1), Clear, Clear, Deep, Deep);
	}

	// Speed strip: thin leaning ticks, lit up to the current speed, the last fifth in magenta.
	const float TopKmh = FMath::Max(V->GetTopSpeedKmh(), 100.f) * 1.15f;
	constexpr int32 Ticks = 40;
	const float Pitch = PW / float(Ticks);
	const float LitF = Saturate(DisplaySpeed / TopKmh) * float(Ticks);
	for (int32 i = 0; i < Ticks; ++i)
	{
		const float On = Saturate(LitF - float(i));
		const bool bHot = i >= Ticks * 4 / 5;
		const FLinearColor Lit = bHot ? ApexUI::HudMagenta : FLinearColor::LerpUsingHSV(ApexUI::HudCyan, FLinearColor::White, 0.25f);
		const FLinearColor Dim = bHot ? FLinearColor(0.16f, 0.02f, 0.11f, 0.75f) : FLinearColor(0.05f, 0.08f, 0.15f, 0.75f);
		const float X = LX + Pitch * float(i);
		AddSkewRect(X, TickY, Pitch * 0.55f, TickH, TickH * Lean, FMath::Lerp(Dim, Lit, On));
	}

	// Nitro: three charges.
	const float Gap = Sx(5);
	const float SegW = (PW - 2.f * Gap) / 3.f;
	const float Skew = BarH * Lean;
	const float Strobe = bPerfectWin ? 0.5f + 0.5f * FMath::Sin(Tm * 28.f) : 0.f;
	for (int32 i = 0; i < 3; ++i)
	{
		const float X = LX + float(i) * (SegW + Gap);
		AddSkewRect(X, BarY, SegW, BarH, Skew, FLinearColor(0.012f, 0.02f, 0.05f, 0.85f));
		const float Fill = Saturate(DisplayNitro * 3.f - float(i));
		if (Fill > 0.01f)
		{
			const bool bWhole = Fill >= 0.995f;
			const FLinearColor A = FLinearColor::LerpUsingHSV(WithA(Col, bWhole || bBurn ? 1.f : 0.6f), FLinearColor::White, 0.45f * Strobe);
			const FLinearColor B = FLinearColor::LerpUsingHSV(A, FLinearColor::White, bBurn ? 0.45f + 0.2f * FMath::Sin(Tm * 40.f) : 0.18f);
			const float X1 = X + SegW * Fill;
			AddQuadGradient(FVector2D(X + Skew, BarY), FVector2D(X1 + Skew, BarY), FVector2D(X1, BarY + BarH), FVector2D(X, BarY + BarH), A, B, B, A);
		}
		if (bPerfectWin)
		{
			AddLine(FVector2D(X + Skew, BarY - Sy(1)), FVector2D(X + SegW + Skew, BarY - Sy(1)), Sx(2), WithA(FLinearColor::White, 0.4f + 0.6f * Strobe));
			AddLine(FVector2D(X, BarY + BarH + Sy(1)), FVector2D(X + SegW, BarY + BarH + Sy(1)), Sx(2), WithA(FLinearColor::White, 0.4f + 0.6f * Strobe));
		}
	}
	FlushTris();
	// Glow while burning or fully charged, and a flash on the charge that has just filled up.
	const float GlowA = bBurn ? 0.30f : (bFull ? ApexUI::Pulse(Now, 1.6f, 0.08f, 0.26f) : 0.f);
	if (GlowA > 0.01f)
	{
		const float G = Sx(7);
		AddQuadGradient(FVector2D(LX - G, BarY - G), FVector2D(RX + G, BarY - G), FVector2D(RX + G, BarY + BarH * 0.5f), FVector2D(LX - G, BarY + BarH * 0.5f),
			Premul(Col, 0.f), Premul(Col, 0.f), Premul(Col, GlowA), Premul(Col, GlowA));
		AddQuadGradient(FVector2D(LX - G, BarY + BarH * 0.5f), FVector2D(RX + G, BarY + BarH * 0.5f), FVector2D(RX + G, BarY + BarH + G), FVector2D(LX - G, BarY + BarH + G),
			Premul(Col, GlowA), Premul(Col, GlowA), Premul(Col, 0.f), Premul(Col, 0.f));
	}
	const float LT = float(Now - NitroLevelTime);
	if (LT >= 0.f && LT < 0.5f && Level > 0)
	{
		AddSkewRect(LX + float(Level - 1) * (SegW + Gap), BarY - Sy(2), SegW, BarH + Sy(4), Skew, Premul(FLinearColor::White, 0.6f * FMath::Square(1.f - LT / 0.5f)));
	}
	FlushTris(SE_BLEND_Additive);

	// Digits: fixed cells, so nothing jumps; right edge on the block's edge.
	TCHAR Buf[8];
	FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), FMath::Clamp(FMath::RoundToInt(DisplaySpeed), 0, 999));
	const float DigitY = TickY - Sy(38);
	const FLinearColor Tint = bBurn ? FLinearColor::LerpUsingHSV(FLinearColor::White, Col, 0.35f) : FLinearColor::White;
	const float UnitW = float(MeasureText(Str.Kmh, FontTiny).X);
	DrawTextAt(Str.Kmh, FontTiny, RX, TickY - Sy(15), ApexUI::HudCyan, 1.f, 0.5f);
	DrawAscii(Buf, FontSpeed, RX - UnitW - Sx(8), DigitY, Tint, 1.f, 0.5f);

	// Left of the digits, on the same base line: what the nitro is doing.
	const FText* State = &Str.Nitro;
	FLinearColor StateCol = ApexUI::TextDim;
	float StateScale = 1.f;
	if (bPerfectWin)
	{
		State = &Str.Tap;
		StateCol = FLinearColor::LerpUsingHSV(ApexUI::HudCyan, FLinearColor::White, Strobe);
		StateScale = 1.3f;
	}
	else if (Tier == EApexNitroTier::Shockwave) { State = &Str.Shockwave; StateCol = Col; }
	else if (Tier == EApexNitroTier::Perfect) { State = &Str.Perfect; StateCol = Col; }
	else if (Tier == EApexNitroTier::Normal) { State = &Str.Burning; StateCol = FLinearColor::LerpUsingHSV(Col, FLinearColor::White, 0.3f); }
	else if (bFull) { State = &Str.ShockReady; StateCol = FLinearColor::LerpUsingHSV(Col, FLinearColor::White, ApexUI::Pulse(Now, 2.f, 0.f, 0.5f)); }
	DrawTextAt(*State, FontSmall, LX, TickY - Sy(16), StateCol, 0.f, 0.5f, StateScale);
}

void AApexHUD::DrawRivalTags(AApexVehicle* V, const FApexRacerStanding* Me, bool bOnline)
{
	// A small place number over the rivals that are really in view, the nearest three ahead plus the one to beat, and one arrow
	// at the bottom edge for a car right behind. Nothing overlaps: a tag that does not fit steps up or stays away.
	const AApexRaceGameState* GS = GetRaceState();
	UWorld* World = GetWorld();
	const APlayerController* PC = GetOwningPlayerController();
	if (!GS || !Me || !World || !PC || !PC->PlayerCameraManager || !Canvas)
	{
		return;
	}
	const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
	const FVector Look = PC->PlayerCameraManager->GetCameraRotation().Vector();
	const FVector MyLoc = V->GetActorLocation();
	const FVector MyFwd = V->GetActorForwardVector().GetSafeNormal2D();
	const FVector MyRight(-MyFwd.Y, MyFwd.X, 0.0);

	struct FPick { const FApexRacerStanding* St; FRivalTag* Tag; float Dist; bool bTarget; };
	TArray<FPick, TInlineAllocator<8>> Ahead;
	const FApexRacerStanding* Behind = nullptr;
	float BehindDist = 5500.f;
	float BehindSide = 0.f;
	// Clear cached visibility before skipping a rival whose updates have stopped.
	for (FRivalTag& T : Tags) { T.bWant = false; }
	for (const FApexRacerStanding& St : GS->Standings)
	{
		AApexVehicle* Other = St.Vehicle.Get();
		if (!Other || St.bIsPlayer || St.bOnlineStale || Other == V || (bOnline && (St.bFinished || Other->IsHidden())))
		{
			continue;
		}
		FRivalTag* Tag = nullptr;
		FRivalTag* Free = nullptr;
		for (FRivalTag& T : Tags)
		{
			if (T.Car.Get() == Other) { Tag = &T; break; }
			if (!T.Car.IsValid() && !Free) { Free = &T; }
		}
		if (!Tag)
		{
			if (!Free) { continue; }
			Tag = Free;
			*Tag = FRivalTag();
			Tag->Car = Other;
		}
		const FVector Rel = Other->GetActorLocation() - MyLoc;
		const float Fwd = float(FVector::DotProduct(Rel, MyFwd));
		if (Other->IsWrecked() || FMath::Abs(Rel.Z) > 2500.0)
		{
			continue;
		}
		if (Fwd < -250.f && -Fwd < BehindDist)
		{
			BehindDist = -Fwd;
			BehindSide = float(FVector::DotProduct(Rel, MyRight));
			Behind = &St;
		}
		const FVector Top = Other->GetActorLocation() + FVector(0.0, 0.0, 95.0);
		const FVector ToTop = Top - Eye;
		if (Fwd > 200.f && FVector::DotProduct(ToTop, Look) > 300.0 && Fwd < 32000.f)
		{
			Tag->bGrudge = Other == V->GetGrudge();
			Tag->Stagger = Other->GetStagger();
			Ahead.Add({ &St, Tag, float(ToTop.Size()), St.Position == Me->Position - 1 || Tag->bGrudge });
			if (Now >= Tag->NextTrace)
			{
				// Seven looks a second at most: is the roof in sight, or is there a building in between?
				Tag->NextTrace = Now + 0.15;
				FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexRivalTag), false, V);
				Q.AddIgnoredActor(Other);
				Tag->bInSight = !World->LineTraceTestByChannel(Eye, Top + FVector(0.0, 0.0, 40.0), ECC_Visibility, Q);
			}
		}
	}
	Ahead.Sort([](const FPick& A, const FPick& B) { return A.Dist < B.Dist; });

	TArray<FVector2D, TInlineAllocator<8>> Placed;
	const float BoxW = Sx(30), BoxH = Sy(25);
	int32 Shown = 0;
	for (const FPick& P : Ahead)
	{
		if (!P.Tag->bInSight || (Shown >= 3 && !P.bTarget))
		{
			continue;
		}
		const FVector Scr = Canvas->Project(P.St->Vehicle->GetActorLocation() + FVector(0.0, 0.0, 95.0));
		FVector2D At(Scr.X, Scr.Y - Sy(20));
		const bool bFrame = At.X > Sx(40) && At.X < W - Sx(40) && At.Y > Sy(130) && At.Y < H * 0.82f
			&& !(At.X < Sx(260) && At.Y < Sy(400)) && !(At.X > W - Sx(340) && (At.Y < Sy(150) || At.Y > H - Sy(170)));
		if (!bFrame)
		{
			continue;
		}
		bool bFits = false;
		for (int32 Try = 0; Try < 3 && !bFits; ++Try)
		{
			bFits = true;
			for (const FVector2D& Q : Placed)
			{
				if (FMath::Abs(Q.X - At.X) < BoxW + Sx(6) && FMath::Abs(Q.Y - At.Y) < BoxH + Sy(4))
				{
					bFits = false;
					At.Y = Q.Y - BoxH - Sy(5);
					break;
				}
			}
		}
		if (!bFits)
		{
			continue;
		}
		Placed.Add(At);
		++Shown;
		P.Tag->bWant = true;
		P.Tag->At = At;
		P.Tag->bTarget = P.bTarget;
		P.Tag->Position = P.St->Position;
		P.Tag->Dist = float(FVector::Dist(P.St->Vehicle->GetActorLocation(), MyLoc));
	}

	TCHAR Buf[16];
	for (FRivalTag& T : Tags)
	{
		T.Alpha = FMath::FInterpConstantTo(T.Alpha, T.bWant ? 1.f : 0.f, Dt, T.bWant ? 6.f : 9.f);
		if (T.Alpha <= 0.02f || !T.bWant)
		{
			continue;   // a tag that lost its car has nowhere to be drawn
		}
		const float Far = 1.f - 0.45f * Saturate((T.Dist - 6000.f) / 20000.f);
		const float A = T.Alpha * (T.bTarget ? 1.f : 0.85f) * FMath::Max(Far, T.bTarget ? 0.8f : 0.f);
		const float Sc = T.bTarget ? 1.f : FMath::Lerp(0.72f, 0.92f, Far);
		const float BW = BoxW * Sc, BH = BoxH * Sc;
		FLinearColor Col = T.bGrudge ? ApexUI::Danger : (T.bTarget ? ApexUI::HudAmber : FLinearColor(0.8f, 0.87f, 1.f));
		if (T.Stagger > 0.f)
		{
			Col = FLinearColor::LerpUsingHSV(ApexUI::HudMagenta, FLinearColor::White, 0.5f + 0.5f * FMath::Sin(float(Now) * 22.f));   // off balance: hit it again
		}
		const float X = float(T.At.X) - BW * 0.5f, Y = float(T.At.Y) - BH * 0.5f;
		AddSkewRect(X - BH * 0.14f, Y, BW, BH, BH * 0.28f, WithA(ApexUI::HudNight, 0.72f * A));
		AddSkewRect(X - BH * 0.14f, Y + BH - Sy(2.5f), BW, Sy(2.5f), Sy(0.8f), WithA(Col, A));
		const FVector2D Tip(T.At.X, Y + BH + Sy(7) * Sc);
		const FLinearColor TC = WithA(Col, 0.9f * A);
		AddTri(FVector2D(Tip.X - Sx(4.5f) * Sc, Y + BH + Sy(1)), FVector2D(Tip.X + Sx(4.5f) * Sc, Y + BH + Sy(1)), Tip, TC, TC, TC);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), T.Position);
		DrawAscii(Buf, FontTag, float(T.At.X), float(T.At.Y) - Sy(1), WithA(T.bTarget ? FLinearColor::LerpUsingHSV(ApexUI::HudAmber, FLinearColor::White, 0.35f) : FLinearColor::White, A), 0.5f, 0.5f, Sc, false);
		if (T.bTarget && T.Dist > 1500.f)
		{
			FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d m"), FMath::RoundToInt(T.Dist / 100.f));
			DrawAscii(Buf, FontTiny, float(T.At.X) + BW * 0.5f + Sx(8), float(T.At.Y), WithA(T.bGrudge ? FLinearColor::LerpUsingHSV(ApexUI::Danger, FLinearColor::White, 0.5f) : FLinearColor::White, 0.85f * A), 0.f, 0.5f);
		}
	}

	// Right behind: an arrow on the bottom edge, on the side that car is on, stronger the closer it is.
	BehindAlpha = FMath::FInterpConstantTo(BehindAlpha, Behind ? 1.f - Saturate((BehindDist - 3000.f) / 2500.f) : 0.f, Dt, 4.f);
	if (Behind)
	{
		BehindX = BehindAlpha < 0.05f ? BehindSide : FMath::FInterpTo(BehindX, BehindSide, Dt, 8.f);
		BehindPos = Behind->Position;
		BehindGap = BehindDist;
	}
	if (BehindAlpha > 0.03f && BehindPos > 0)
	{
		const float A = BehindAlpha;
		const FVector2D At(W * 0.5f + FMath::Clamp(BehindX / 600.f, -1.f, 1.f) * Sx(300), PLATFORM_IOS ? H - SafeBottom - Sy(246) : H - Sy(30));
		const FLinearColor Col = FLinearColor::LerpUsingHSV(ApexUI::Danger, FLinearColor(0.8f, 0.87f, 1.f), Saturate((BehindGap - 700.f) / 1500.f));
		const float BW = Sx(74), BH = Sy(23);
		AddSkewRect(float(At.X) - BW * 0.5f - BH * 0.14f, float(At.Y) - BH * 0.5f, BW, BH, BH * 0.28f, WithA(ApexUI::HudNight, 0.7f * A));
		const FLinearColor TC = WithA(Col, A);
		AddTri(FVector2D(At.X - Sx(7), At.Y + BH * 0.5f + Sy(2)), FVector2D(At.X + Sx(7), At.Y + BH * 0.5f + Sy(2)), FVector2D(At.X, At.Y + BH * 0.5f + Sy(11)), TC, TC, TC);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), BehindPos);
		DrawAscii(Buf, FontTag, float(At.X) - Sx(20), float(At.Y) - Sy(1), WithA(FLinearColor::White, A), 0.5f, 0.5f, 0.85f, false);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d m"), FMath::Max(1, FMath::RoundToInt((BehindGap - 450.f) / 100.f)));
		DrawAscii(Buf, FontTiny, float(At.X) + Sx(14), float(At.Y), WithA(FLinearColor::White, 0.85f * A), 0.5f, 0.5f);
	}
	FlushTris();
}

void AApexHUD::DrawDriftAndAir(AApexVehicle* V)
{
	TCHAR Buf[32];

	// Live drift chain meter low centre: score, chain multiplier chip, slip-angle bar.
	// The multiplier mirrors AApexVehicle::DriftChainMultiplier (1 + 0.5 per linked drift, max x3): a drift that
	// starts while a chain score is still banked links into it.
	// apex.HUD.Demo: a linked chain of three drifts with short gaps (display only).
	const float DemoT = float(Now - DemoDriftStart);
	const bool bDemoDrift = DemoT >= 0.f && DemoT < 4.6f;
	const bool bDriftNow = bDemoDrift ? (FMath::Fmod(DemoT, 1.5f) < 1.15f && DemoT < 4.4f) : V->IsDrifting();
	const float Score = bDemoDrift ? 40.f + 620.f * DemoT : V->GetDriftChainScore();
	if (bDriftNow && !bHudWasDrifting)
	{
		DriftChainCount = Score >= 1.f ? FMath::Min(DriftChainCount + 1, 5) : 1;
	}
	else if (!bDriftNow && Score < 1.f)
	{
		DriftChainCount = 0;
	}
	bHudWasDrifting = bDriftNow;
	const float Mult = FMath::Min(1.f + 0.5f * float(FMath::Max(DriftChainCount - 1, 0)), 3.f);
	if (!FMath::IsNearlyEqual(Mult, LastDriftMult))
	{
		if (Mult > LastDriftMult)
		{
			DriftMultChangeTime = Now;
		}
		LastDriftMult = Mult;
	}

	const bool bChainLive = Score >= 1.f && (bDriftNow || DriftChainCount > 0);
	DriftAlpha = FMath::FInterpTo(DriftAlpha, bChainLive ? (bDriftNow ? 1.f : 0.7f) : 0.f, Dt, bChainLive ? 12.f : 5.f);
	if (bChainLive)
	{
		LastDriftScore = Score;
	}
	if (DriftAlpha > 0.02f)
	{
		const float CX = W * 0.5f;
		const float CY = PLATFORM_IOS ? H - SafeBottom - Sy(302) : H - Sy(94);
		const FLinearColor DriftCol = ApexUI::HudViolet;
		const FLinearColor Hot = FLinearColor::LerpUsingHSV(ApexUI::HudViolet, ApexUI::HudMagenta, 0.5f);

		FormatGroupedInt(Buf, UE_ARRAY_COUNT(Buf), FMath::RoundToInt(LastDriftScore));
		const float Throb = bDriftNow ? 1.f + 0.03f * FMath::Sin(float(Now) * 18.f) : 1.f;
		const float ScoreW = MeasureAscii(Buf, FontBanner, Throb);

		// Plate behind the meter.
		const float PlateW = FMath::Max(ScoreW + Sx(250), Sx(380));
		const FLinearColor Deep = WithA(ApexUI::HudNight, 0.7f * DriftAlpha);
		const FLinearColor Clear = WithA(ApexUI::HudNight, 0.f);
		const float PY0 = CY - Sy(30);
		const float PY1 = CY + Sy(36);
		AddQuadGradient(FVector2D(CX - PlateW * 0.5f, PY0), FVector2D(CX, PY0), FVector2D(CX, PY1), FVector2D(CX - PlateW * 0.5f, PY1), Clear, Deep, Deep, Clear);
		AddQuadGradient(FVector2D(CX, PY0), FVector2D(CX + PlateW * 0.5f, PY0), FVector2D(CX + PlateW * 0.5f, PY1), FVector2D(CX, PY1), Deep, Clear, Clear, Deep);

		// Slip-angle bar under the score, filling outward from the centre.
		const float BarW = Sx(260);
		const float Angle01 = bDemoDrift ? (bDriftNow ? 0.55f + 0.3f * FMath::Sin(DemoT * 5.f) : 0.f) : Saturate(V->GetDriftAngle() / 40.f);
		const float BY = CY + Sy(26);
		AddSkewRect(CX - BarW * 0.5f, BY, BarW, Sy(5), Sx(3), FLinearColor(0.03f, 0.04f, 0.1f, 0.85f * DriftAlpha));
		const FLinearColor BarCol = WithA(FLinearColor::LerpUsingHSV(ApexUI::HudCyan, Hot, Angle01), DriftAlpha);
		AddSkewRect(CX - BarW * 0.5f * Angle01, BY, BarW * Angle01, Sy(5), Sx(3), BarCol);

		// Multiplier chip on the right of the score.
		const float MT = float(Now - DriftMultChangeTime);
		const float ChipPunch = (MT >= 0.f && MT < 0.6f) ? 1.f + 0.35f * FMath::Exp(-MT * 8.f) : 1.f;
		const float ChipX = CX + ScoreW * 0.5f + Sx(18);
		const float ChipW = Sx(66) * ChipPunch;
		const float ChipH = Sy(32) * ChipPunch;
		const FLinearColor ChipCol = Mult >= 3.f ? ApexUI::HudMagenta : (Mult >= 2.f ? Hot : DriftCol);
		AddSkewRect(ChipX, CY - ChipH * 0.5f, ChipW, ChipH, Sx(8), WithA(ChipCol, 0.9f * DriftAlpha));
		AddSkewRect(ChipX - Sx(7), CY - ChipH * 0.5f, Sx(3), ChipH, Sx(8), WithA(FLinearColor::White, 0.8f * DriftAlpha));
		FlushTris();

		DrawTextAt(Str.Drift, FontSmall, CX - ScoreW * 0.5f - Sx(16), CY, WithA(FLinearColor::LerpUsingHSV(DriftCol, FLinearColor::White, 0.35f), DriftAlpha), 1.f, 0.5f);
		DrawAscii(Buf, FontBanner, CX, CY - Sy(2), WithA(FLinearColor::White, DriftAlpha), 0.5f, 0.5f, Throb);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("x%.1f"), Mult);
		DrawAscii(Buf, FontMedium, ChipX + ChipW * 0.5f + Sx(4), CY, WithA(FLinearColor::White, DriftAlpha), 0.5f, 0.5f, ChipPunch, false);
	}

	// Hang-time counter, low centre: the car is in the air, so nothing is hidden there, and no drift meter is up.
	const float Air = V->GetAirTime();
	const bool bAir = V->IsAirborne() && Air > 0.35f;
	AirAlpha = FMath::FInterpTo(AirAlpha, bAir ? 1.f : 0.f, Dt, bAir ? 10.f : 4.f);
	if (bAir)
	{
		LastAirTime = Air;
	}
	if (AirAlpha > 0.02f)
	{
		const float CX = W * 0.5f;
		const float CY = PLATFORM_IOS ? H - SafeBottom - Sy(302) : H - Sy(100);
		const bool bBig = LastAirTime > 1.2f;
		const FLinearColor Col = bBig ? ApexUI::HudAmber : ApexUI::HudCyan;
		// Arc that fills over the first 2 s of hang time.
		const float Fill = Saturate(LastAirTime / 2.f);
		const float R0 = Sx(46);
		AddArc(FVector2D(CX, CY), R0, R0 + Sx(4), -90.f, 270.f, 48, WithA(ApexUI::HudNight, 0.6f * AirAlpha), WithA(ApexUI::HudNight, 0.6f * AirAlpha));
		AddArc(FVector2D(CX, CY), R0, R0 + Sx(4), -90.f, -90.f + 360.f * Fill, FMath::Max(2, FMath::RoundToInt(48.f * Fill)), WithA(Col, AirAlpha), WithA(FLinearColor::White, AirAlpha));
		FlushTris();
		DrawTextAt(Str.Air, FontTiny, CX, CY - Sy(22), WithA(Col, AirAlpha), 0.5f, 0.5f, 1.f, false);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%.1fs"), LastAirTime);
		DrawAscii(Buf, FontPopup, CX, CY + Sy(4), WithA(FLinearColor::White, AirAlpha), 0.5f, 0.5f, bBig ? 1.12f : 1.f);
	}
}

void AApexHUD::DrawPlate(const FText& Text, const FText& Sub, const FLinearColor& Color, float CenterY, float Open, float Alpha, float Flash, bool bBig)
{
	if (Alpha <= 0.01f || Open <= 0.01f)
	{
		return;
	}
	const int32 Font = bBig ? FontBanner : FontPopup;
	const float TW = float(MeasureText(Text, Font).X);
	const float SW = Sub.IsEmpty() ? 0.f : float(MeasureText(Sub, FontMedium).X);
	const float Gap = Sub.IsEmpty() ? 0.f : Sx(18);
	const float Pad = Sx(28);
	const float PH = Sy(bBig ? 62.f : 46.f);
	const float Lean = PH * 0.28f;
	const float Full = TW + Gap + SW + 2.f * Pad;
	// (It never shows without its words: it comes in at full width less a little, text and all.)
	const float PW = Full * FMath::Lerp(0.9f, 1.f, Open);
	const float X = W * 0.5f - PW * 0.5f - Lean * 0.5f;
	const float Y = CenterY - PH * 0.5f;
	AddSkewRect(X, Y, PW, PH, Lean, WithA(ApexUI::HudNight, 0.78f * Alpha));
	AddSkewRect(X, Y, Sx(5), PH, Lean, WithA(Color, Alpha));
	AddSkewRect(X + PW - Sx(5), Y, Sx(5), PH, Lean, WithA(Color, Alpha));
	FlushTris();
	if (Flash > 0.02f)
	{
		AddSkewRect(X, Y, PW, PH, Lean, Premul(FLinearColor::LerpUsingHSV(Color, FLinearColor::White, 0.3f), 0.32f * FMath::Min(Flash, 1.f) * Alpha));
		FlushTris(SE_BLEND_Additive);
	}
	const float TA = Alpha;
	const float TX = W * 0.5f - 0.5f * (TW + Gap + SW);
	DrawTextAt(Text, Font, TX, CenterY, WithA(FLinearColor::LerpUsingHSV(Color, FLinearColor::White, 0.72f), TA), 0.f, 0.5f);
	if (!Sub.IsEmpty())
	{
		DrawTextAt(Sub, FontMedium, TX + TW + Gap, CenterY + Sy(bBig ? 5.f : 1.f), WithA(FLinearColor::LerpUsingHSV(ApexUI::HudAmber, FLinearColor::White, 0.3f), TA), 0.f, 0.5f);
	}
}

void AApexHUD::DrawPopups()
{
	// One callout at a time, on one line close under the progress strip: that part of the picture is sky, and the road,
	// the rivals and the horizon stay clear. The rest wait; a lap banner has the place first.
	auto Pop = [this]()
	{
		for (int32 i = 0; i + 1 < NumPopups; ++i)
		{
			Popups[i] = Popups[i + 1];
		}
		--NumPopups;
	};
	const bool bBannerLive = !BannerText.IsEmpty() && Now - BannerTime >= 0.0 && Now - BannerTime < BannerLife;
	while (NumPopups > 0 && Popups[0].Age <= 0.f && Now - Popups[0].QueuedAt > 2.6)
	{
		Pop();   // waited too long to still be news
	}
	if (NumPopups == 0 || (bBannerLive && Popups[0].Age <= 0.f))
	{
		return;
	}
	FApexHudPopup& P = Popups[0];
	P.Age += FMath::Max(Dt, 0.0001f);
	P.Punch = FMath::Max(0.f, P.Punch - Dt * 5.f);
	constexpr float Out = 0.16f;
	if (NumPopups > 1 || bBannerLive)
	{
		P.Life = FMath::Min(P.Life, FMath::Max(P.Age + Out, 0.85f));   // somebody is waiting
	}
	if (P.Age >= P.Life)
	{
		Pop();
		return;
	}
	const float Open = ApexUI::EaseOutCubic(P.Age / 0.16f);
	const float Alpha = Saturate((P.Life - P.Age) / Out) * Saturate(P.Age / 0.07f);
	const float Flash = FMath::Exp(-P.Age * 9.f) + 0.8f * P.Punch * P.Punch;
	DrawPlate(P.Text, P.Sub, P.Color, Sy(102) - (1.f - Alpha) * Sy(8), Open, Alpha, Flash, false);
}

void AApexHUD::DrawMinorPopups()
{
	int32 Write = 0;
	for (int32 i = 0; i < NumMinor; ++i)
	{
		Minor[i].Age += Dt;
		if (Minor[i].Age < Minor[i].Life)
		{
			if (Write != i)
			{
				Minor[Write] = Minor[i];
			}
			++Write;
		}
	}
	NumMinor = Write;
	if (NumMinor == 0)
	{
		return;
	}

	// Right-edge chips under the timer: slide in from the edge, fade out.
	const float RX = W - SafeRight - Sx(Margin);
	for (int32 i = 0; i < NumMinor; ++i)
	{
		FApexHudPopup& P = Minor[i];
		P.Y = FMath::FInterpTo(P.Y, 172.f + 40.f * float(i), Dt, 14.f);
		const float In = ApexUI::EaseOutBack(Saturate(P.Age / 0.2f), 1.8f);
		const float FadeOut = Saturate((P.Life - P.Age) / 0.3f);
		const float Alpha = Saturate(P.Age / 0.05f) * FadeOut;
		const FVector2D TS = MeasureText(P.Text, FontSmall);
		const float ChipW = float(TS.X) + Sx(44);
		const float ChipH = Sy(34);
		const float X = RX - ChipW + (1.f - In) * Sx(140) + (1.f - FadeOut) * Sx(30);
		const float Y = Sy(P.Y) + (PLATFORM_IOS ? SafeTop + Sy(145) : 0.f);
		AddSkewRect(X, Y - ChipH * 0.5f, ChipW, ChipH, Sx(10), WithA(ApexUI::HudNight, 0.78f * Alpha));
		AddSkewRect(X + Sx(4), Y - ChipH * 0.5f, Sx(5), ChipH, Sx(10), WithA(P.Color, Alpha));
		FlushTris();
		DrawTextAt(P.Text, FontSmall, X + Sx(24), Y, WithA(FLinearColor::LerpUsingHSV(P.Color, FLinearColor::White, 0.5f), Alpha), 0.f, 0.5f);
	}
}

void AApexHUD::DrawBanner()
{
	const float T = float(Now - BannerTime);
	if (T < 0.f || T > BannerLife || BannerText.IsEmpty())
	{
		return;
	}
	DrawPlate(BannerText, BannerSub, BannerColor, Sy(110), ApexUI::EaseOutCubic(T / 0.2f), Saturate((BannerLife - T) / 0.25f), FMath::Exp(-T * 7.f), true);
}

void AApexHUD::DrawHints(AApexVehicle* V, EApexRacePhase Phase)
{
	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	const APlayerController* PC = GetOwningPlayerController();
	static const bool bForce = FParse::Param(FCommandLine::Get(), TEXT("ApexHints"));   // test shots
	if (!V || !PC || !GI || (GI->GetRacesPlayed() >= 3 && !bForce && !ApexCareer::Valid(GI->ActiveEvent())) || Phase == EApexRacePhase::Finished || Phase == EApexRacePhase::PreRace)
	{
		return;
	}
	if (FMath::Abs(PC->GetInputAnalogKeyState(EKeys::Gamepad_LeftX)) > 0.3f || PC->GetInputAnalogKeyState(EKeys::Gamepad_RightTriggerAxis) > 0.3f) { bHintPad = true; }
	else if (PC->IsInputKeyDown(EKeys::W) || PC->IsInputKeyDown(EKeys::Up) || PC->IsInputKeyDown(EKeys::A) || PC->IsInputKeyDown(EKeys::D)) { bHintPad = false; }

	// What has just been done needs no teaching any more.
	const AApexRaceGameMode* GM = GetRaceMode();
	const float RaceT = GM ? GM->GetRaceTime() : 0.f;
	const bool bRacing = Phase == EApexRacePhase::Racing && RaceT > 1.f;
	const EApexNitroTier Tier = V->GetNitroTier();
	// A lesson stays replayable. Only the scorer knows whether the landing was accepted.
	const bool bBannerLive = !BannerText.IsEmpty() && Now - BannerTime >= 0.0 && Now - BannerTime <= BannerLife;
	if (GM && !NumPopups && !bBannerLive && !NumMinor && ApexCareer::Valid(GI->ActiveEvent()) && Phase == EApexRacePhase::Racing)
	{
		const int32 Index = GI->ActiveEvent();
		const auto& Stage = ApexCareer::Tour[Index];
		const int32 Progress = GM->CampaignProgress(Index);
		TCHAR Goal[96];
		FCString::Snprintf(Goal, UE_ARRAY_COUNT(Goal), TEXT("TOP %d   /   %s  %d / %d"), Stage.Place,
			UTF8_TO_TCHAR(ApexCareer::SkillName(Stage.Target)), Progress, Stage.Goal);
		const float X = (W + SafeLeft - SafeRight) * 0.5f;
		const float Y = SafeTop + Sy(94.f);
		AddSkewRect(X - Sx(314.f), Y - Sy(20.f), Sx(628.f), Sy(40.f), Sx(10.f), WithA(ApexUI::HudNight, .82f));
		FlushTris();
		DrawAscii(Goal, FontSmall, X, Y, Progress >= Stage.Goal ? ApexUI::Success : ApexUI::Gold, .5f, .5f);
	}
	const bool bSpinLesson = ApexCareer::Valid(GI->ActiveEvent()) &&
		ApexCareer::Tour[GI->ActiveEvent()].Target == ApexCareer::Skill::Spin;
	const uint32 Before = Learnt;
	Learnt |= GM && GM->GetPlayerDriftPoints() > 0 ? 1u << HintDrift : 0u;
	Learnt |= Tier == EApexNitroTier::Normal ? 1u << HintNitro : 0u;
	Learnt |= Tier == EApexNitroTier::Perfect ? 1u << HintPerfect : 0u;
	Learnt |= Tier == EApexNitroTier::Shockwave ? (1u << HintShock) | (1u << HintNitro) : 0u;
	Learnt |= V->Stats.Takedowns > 0 ? 1u << HintTakedown : 0u;
	Learnt |= GM && (bSpinLesson ? GM->CampaignProgress(GI->ActiveEvent()) : GM->GetPlayerBarrelRolls()) > 0 ? 1u << HintRoll : 0u;

	if (HintNow >= 0)
	{
		HintAge += Dt;
		if (HintDoneAge < 0.f && (Learnt & (1u << HintNow)) && !(Before & (1u << HintNow))) { HintDoneAge = 0.f; }
		HintDoneAge += HintDoneAge >= 0.f ? Dt : 0.f;
		const float Limit = HintNow == HintStart ? 20.f : (HintNow == HintRoll ? 2.6f : 6.5f);
		if (HintAge > Limit || HintDoneAge > 0.9f || (HintNow == HintStart && RaceT > 0.3f && Phase == EApexRacePhase::Racing) || V->IsWrecked())
		{
			HintLast = HintNow;
			HintNow = -1;
			HintDoneAge = -1.f;
			HintGap = 3.f;
			return;
		}
	}
	else
	{
		HintGap -= Dt;
		if (HintGap > 0.f && Phase == EApexRacePhase::Racing) { return; }
		// The next one that fits what is happening, twice a race at the most.
		bool Fits[HintNum] = {};
		Fits[HintStart] = Phase == EApexRacePhase::Countdown;
		if (bRacing && !V->IsWrecked())
		{
			const AApexTrack* Track = AApexTrack::Get(this);
			const float Kmh = V->GetForwardSpeedKmh();
			float Curve = 0.f;
			if (Track && Track->GetNumRoads() > 0 && Track->GetRoad(0).Samples.Num() > 0)
			{
				const FApexTrackRoad& Road = Track->GetRoad(0);
				const float At = Track->GetDistanceAlongTrack(V->GetActorLocation()) + V->GetVelocity().Size() * 1.3f;
				Curve = FMath::Abs(Road.Samples[FMath::FloorToInt(At / Road.Spacing) % Road.Samples.Num()].Curvature);
			}
			const float Bar = V->GetNitroAmount();
			Fits[HintRoll] = V->IsAirborne() && V->GetAirTime() > 0.45f && V->GetAirTime() < 0.8f && V->GetVelocity().Z > 0.0;
			Fits[HintDrift] = Kmh > 120.f && Curve > 1.f / 26000.f && !V->IsAirborne();
			Fits[HintShock] = Bar >= 0.995f && Tier == EApexNitroTier::Off;
			Fits[HintNitro] = Bar > 0.3f && Tier == EApexNitroTier::Off && Curve < 1.f / 60000.f && Kmh > 90.f;
			Fits[HintPerfect] = Tier == EApexNitroTier::Normal && Bar > 0.2f;
			if (!GI->Online().IsOnlineRace() && RaceT > 14.f && Kmh > 120.f)
			{
				for (const FRivalTag& T : Tags) { Fits[HintTakedown] |= T.bWant && T.Dist < 2200.f; }
			}
		}
		static const int32 Order[] = { HintStart, HintRoll, HintDrift, HintNitro, HintPerfect, HintShock, HintTakedown };
		for (const int32 i : Order)
		{
			if (Fits[i] && !(Learnt & (1u << i)) && HintShown[i] < 2 && (i != HintLast || HintGap < -25.f))
			{
				HintNow = i;
				HintAge = 0.f;
				HintDoneAge = -1.f;
				++HintShown[i];
				break;
			}
		}
		if (HintNow < 0) { return; }
	}

	struct FLine { FText Key, Pad, Key2, Pad2, Text; };
	static const FLine Lines[HintNum] = {
		{ LOCTEXT("HKeyW", "W"), LOCTEXT("HPadRT", "RT"), FText::GetEmpty(), FText::GetEmpty(), LOCTEXT("HintStart", "RIGHT ON GO: PERFECT START") },
		{ LOCTEXT("HKeySpace", "SPACE"), LOCTEXT("HPadA", "RB"), LOCTEXT("HKeyAD", "A / D"), LOCTEXT("HPadLS", "STICK"), LOCTEXT("HintDrift", "DRIFT THE BEND, FILL THE NITRO") },
		{ LOCTEXT("HKeyShift", "SHIFT"), LOCTEXT("HPadLB", "LB"), FText::GetEmpty(), FText::GetEmpty(), LOCTEXT("HintNitro", "HOLD FOR NITRO") },
		{ LOCTEXT("HKeyShift", "SHIFT"), LOCTEXT("HPadLB", "LB"), FText::GetEmpty(), FText::GetEmpty(), LOCTEXT("HintPerfect", "LET GO, TAP AGAIN WHEN THE BAR FLASHES") },
		{ LOCTEXT("HKeyShift", "SHIFT"), LOCTEXT("HPadLB", "LB"), FText::GetEmpty(), FText::GetEmpty(), LOCTEXT("HintShock", "FULL BAR: SHOCKWAVE") },
		{ FText::GetEmpty(), FText::GetEmpty(), FText::GetEmpty(), FText::GetEmpty(), LOCTEXT("HintTakedown", "SWERVE INTO A RIVAL'S DOOR TO TAKE IT OUT") },
		{ LOCTEXT("HKeyQE", "Q / E"), LOCTEXT("HPadRS", "RIGHT STICK"), FText::GetEmpty(), FText::GetEmpty(), LOCTEXT("HintRoll", "FULL ROLL   /   LAND UPRIGHT") },
	};
#if PLATFORM_IOS
	if (const AApexPlayerController* Driver = Cast<AApexPlayerController>(PC); Driver && Driver->UsingTouchDrive()) { bHintPad = false; }
#endif
	FLine L = Lines[HintNow];
	if (bSpinLesson && HintNow == HintRoll)
	{
		L.Key = LOCTEXT("HKeyAD", "A / D");
		L.Pad = LOCTEXT("HPadLS", "STICK");
		L.Text = LOCTEXT("SpinHint", "CENTRE THEN STEER AGAIN TO SPIN");
	}
	FText K1 = bHintPad ? ApexPad::Label(L.Pad) : L.Key;
	FText K2 = bHintPad ? ApexPad::Label(L.Pad2) : L.Key2;
#if PLATFORM_IOS
	if (!bHintPad)
	{
		switch (HintNow)
		{
		case HintStart:
			K1 = LOCTEXT("MobileStartButton", "START");
			L.Text = LOCTEXT("MobileLaunchHint", "TAP ON GO FOR A BOOST");
			break;
		case HintDrift:
		case HintRoll:
		{
			K1 = HintNow == HintDrift ? LOCTEXT("MobileDrift", "DRIFT") : LOCTEXT("MobileRoll", "ROLL");
			const AApexPlayerController* Driver = Cast<AApexPlayerController>(PC);
			K2 = Driver && Driver->UsingTilt() ? LOCTEXT("TiltHint", "TILT") : LOCTEXT("ArrowHint", "ARROW");
			if (HintNow == HintRoll && bSpinLesson)
			{
				K1 = K2;
				K2 = FText::GetEmpty();
				L.Text = LOCTEXT("TouchSpin", "CENTRE THEN STEER   /   NO ROLL");
				break;
			}
			L.Text = HintNow == HintDrift ? LOCTEXT("DriftHint", "HOLD THROUGH A TURN") : LOCTEXT("RollHint", "ROLL AND LAND UPRIGHT");
			break;
		}
		case HintNitro:
		case HintPerfect:
		case HintShock: K1 = LOCTEXT("TouchNitro", "NITRO"); break;
		default: break;
		}
	}
#endif
	const bool bDone = HintDoneAge >= 0.f;
	const float A = Saturate(HintAge / 0.18f) * (bDone ? Saturate((0.9f - HintDoneAge) / 0.25f) : 1.f);
	const float HintScale = PLATFORM_IOS ? 1.45f : 1.f;
	const float PadX = Sx(20), Gap = Sx(10), Cap = Sy(28)*HintScale, CapPad = Sx(11);
	const float TW = float(MeasureText(L.Text, FontSmall).X)*HintScale;
	const float W1 = K1.IsEmpty() ? 0.f : FMath::Max(float(MeasureText(K1, FontSmall).X)*HintScale + 2.f * CapPad, Cap);
	const float W2 = K2.IsEmpty() ? 0.f : FMath::Max(float(MeasureText(K2, FontSmall).X)*HintScale + 2.f * CapPad, Cap);
	const float Full = 2.f * PadX + TW + (W1 > 0.f ? W1 + Gap : 0.f) + (W2 > 0.f ? W2 + Gap + Sx(16) : 0.f);
	// (On the grid at the foot of the picture: up there it lay across the START board and its lights.)
	const float PH = Sy(44)*HintScale, CY = (HintNow == HintStart ? H - SafeBottom - Sy(PLATFORM_IOS ? 296 : 96) : SafeTop + Sy(PLATFORM_IOS ? 200 : 164)) + (1.f - Saturate(HintAge / 0.18f)) * Sy(8);
	float X = W * 0.5f - Full * 0.5f;
	const FLinearColor Edge = bDone ? ApexUI::Success : ApexUI::HudCyan;
	AddSkewRect(X, CY - PH * 0.5f, Full, PH, PH * 0.2f, WithA(ApexUI::HudNight, 0.8f * A));
	AddSkewRect(X, CY + PH * 0.5f - Sy(2), Full, Sy(2), Sy(0.4f), WithA(Edge, 0.9f * A));
	X += PadX;
	const FLinearColor CapCol = bDone ? ApexUI::Success : FLinearColor::White;
	auto DrawCap = [&](const FText& K, float KW)
	{
		AddRect(X, CY - Cap * 0.5f, KW, Cap, WithA(CapCol, 0.92f * A));
		AddRect(X + Sx(1.5f), CY - Cap * 0.5f + Sx(1.5f), KW - Sx(3), Cap - Sx(5), FLinearColor(0.02f, 0.03f, 0.06f, 0.96f * A));
		FlushTris();
		DrawTextAt(K, FontSmall, X + KW * 0.5f, CY - Sy(1), WithA(CapCol, A), 0.5f, 0.5f, HintScale, false);
		X += KW + Gap;
	};
	FlushTris();
	if (W1 > 0.f) { DrawCap(K1, W1); }
	if (W2 > 0.f)
	{
		DrawTextAt(LOCTEXT("HintPlus", "+"), FontSmall, X + Sx(3), CY, WithA(FLinearColor::White, A), 0.5f, 0.5f, HintScale);
		X += Sx(16);
		DrawCap(K2, W2);
	}
	DrawTextAt(L.Text, FontSmall, X, CY, WithA(bDone ? FLinearColor::LerpUsingHSV(ApexUI::Success, FLinearColor::White, 0.4f) : FLinearColor::White, A), 0.f, 0.5f);
}

void AApexHUD::DrawWrongWay()
{
	if (!bWrongWay)
	{
		return;
	}
	const float T = float(Now - WrongWayStart);
	const float In = ApexUI::EaseOutBack(T / 0.25f, 2.f);
	const float Blink = FMath::Frac(T * 2.2f) < 0.62f ? 1.f : 0.45f;
	const float CX = W * 0.5f;
	const float CY = H * 0.34f;
	const float PW = Sx(520) * In;
	const float PH = Sy(104);
	AddSkewRect(CX - PW * 0.5f, CY - PH * 0.5f, PW, PH, Sx(16), WithA(ApexUI::Danger, 0.78f * Blink));
	AddEdgeGlow(Sy(120), WithA(ApexUI::Danger, 0.18f * Blink));
	// Chevrons pointing back the way you should be going (down-screen = behind you).
	for (int32 k = 0; k < 3; ++k)
	{
		const float Phase = FMath::Frac(T * 1.5f - float(k) * 0.25f);
		const float Alpha = Blink * (0.35f + 0.65f * (1.f - Phase));
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const float X = CX + float(Side) * (PW * 0.5f + Sx(40) + Sx(26) * float(k));
			const FVector2D Tip(X + float(Side) * Sx(14), CY);
			AddTri(FVector2D(X - float(Side) * Sx(6), CY - Sy(26)), Tip, FVector2D(X - float(Side) * Sx(6), CY + Sy(26)),
				WithA(ApexUI::Danger, Alpha), WithA(FLinearColor::White, Alpha), WithA(ApexUI::Danger, Alpha));
		}
	}
	FlushTris();
	DrawTextAt(Str.WrongWay, FontBanner, CX, CY - Sy(10), WithA(FLinearColor::White, FMath::Max(Blink, 0.7f)), 0.5f, 0.5f, In);
	DrawTextAt(Str.TurnAround, FontSmall, CX, CY + Sy(30), WithA(FLinearColor::White, 0.85f), 0.5f, 0.5f);
}

void AApexHUD::DrawCountdown(EApexRacePhase Phase)
{
	const FVector2D C(W * 0.5f, H * 0.38f);
	if (LastCountdown >= 1 && (Phase == EApexRacePhase::Countdown || Phase == EApexRacePhase::PreRace))
	{
		const float T = float(Now - CountdownChangeTime);
		const float Alpha = Saturate(1.f - (T - 0.7f) / 0.3f);
		const FLinearColor Col = LastCountdown >= 3 ? ApexUI::HudMagenta : (LastCountdown == 2 ? ApexUI::HudViolet : ApexUI::HudCyan);

		const float RingR = Sy(110) + T * Sy(280);
		const float RingT = Sy(14) * (1.f - Saturate(T));
		AddArc(C, FMath::Max(0.f, RingR - RingT), RingR, 0.f, 360.f, 64, Premul(Col, 0.45f * Alpha), Premul(Col, 0.45f * Alpha));
		FlushTris(SE_BLEND_Additive);

		const int32 DigitTex = LastCountdown >= 3 ? TexCount3 : (LastCountdown == 2 ? TexCount2 : TexCount1);
		if (LastCountdown <= 3 && HasTex(DigitTex))
		{
			// Kit digit: scale punch 1.3 -> 1.0 with a flash.
			const float Scale = 1.3f * FMath::Lerp(1.45f, 1.f, ApexUI::EaseOutBack(Saturate(T / 0.2f), 2.2f));
			DrawTexCentered(DigitTex, C, Scale, WithA(FLinearColor::White, Alpha));
			const float Flash = FMath::Exp(-T * 9.f);
			if (Flash > 0.02f)
			{
				DrawTexCentered(DigitTex, C, Scale, FLinearColor(3.f, 3.f, 3.f, 0.5f * Flash * Alpha));
			}
		}
		else
		{
			const float Scale = 1.f + 1.1f * FMath::Exp(-T * 10.f);
			TCHAR Buf[8];
			FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), LastCountdown);
			DrawAscii(Buf, FontCountdown, float(C.X), float(C.Y), WithA(Col, Alpha), 0.5f, 0.5f, Scale);
		}
	}

	const float G = float(Now - GoTime);
	if (G >= 0.f && G < 1.1f)
	{
		const float Alpha = Saturate(1.f - (G - 0.7f) / 0.4f);
		// One quick thin ring that is gone before it reaches the road the player needs.
		const float RingK = Saturate(G / 0.35f);
		const float RingR = Sy(150) + ApexUI::EaseOutCubic(RingK) * Sy(230);
		if (RingK < 1.f)
		{
			const FLinearColor RingCol = Premul(FLinearColor(1.f, 0.93f, 0.8f), 0.4f * (1.f - RingK));
			AddArc(C, RingR - Sy(5) * (1.f - 0.6f * RingK), RingR, 0.f, 360.f, 72, RingCol, RingCol);
		}
		FlushTris(SE_BLEND_Additive);
		if (HasTex(TexCountGo))
		{
			// GO! slams in, holds 0.6 s, then grows a little as it fades.
			const float Scale = 0.95f * FMath::Lerp(1.6f, 1.f, ApexUI::EaseOutBack(Saturate(G / 0.2f), 2.4f)) * (1.f + 0.25f * Saturate((G - 0.7f) / 0.4f));
			DrawTexCentered(TexCountGo, C, Scale, WithA(FLinearColor::White, Alpha));
			const float Flash = FMath::Exp(-G * 8.f);
			if (Flash > 0.02f)
			{
				DrawTexCentered(TexCountGo, C, Scale, FLinearColor(3.f, 3.f, 3.f, 0.5f * Flash * Alpha));
			}
		}
		else
		{
			const float Scale = 1.f + 1.3f * FMath::Exp(-G * 9.f);
			DrawTextAt(Str.Go, FontCountdown, float(C.X), float(C.Y), WithA(ApexUI::Success, Alpha), 0.5f, 0.5f, Scale);
		}
	}
}

void AApexHUD::DrawWreck(AApexVehicle* V)
{
	UWorld* World = GetWorld();
	const bool bWrecked = V->IsWrecked();
	if (bWrecked && !bWasWrecked)
	{
		WreckRealTime = Now;
		WreckGameTime = World ? float(World->GetTimeSeconds()) : 0.f;
	}
	bWasWrecked = bWrecked;
	if (!bWrecked)
	{
		return;
	}

	const float T = float(Now - WreckRealTime);
	// A red blink on the hit, then only the edge: the picture behind it is the crash.
	AddRect(0.f, 0.f, W, H, WithA(ApexUI::Danger, 0.16f * FMath::Exp(-T * 5.f)));
	AddEdgeGlow(Sy(130), WithA(ApexUI::Danger, 0.10f + 0.35f * FMath::Exp(-T * 2.5f)));
	FlushTris();

	const float Shake = Sx(12) * FMath::Exp(-T * 4.f) * FMath::Sin(T * 64.f);
	const float Scale = 0.46f * (1.f + 0.6f * FMath::Exp(-T * 8.f));
	const float TextY = H * 0.24f;   // over the sky, clear of the tumbling car and the road ahead
	const FLinearColor Col = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Danger, Saturate(T * 2.f) * 0.6f);
	DrawTextAt(Str.Wrecked, FontCountdown, W * 0.5f + Shake, TextY, Col, 0.5f, 0.5f, Scale);

	// Respawn progress (the car respawns ~2 s of game time after the wreck).
	const float GameT = World ? float(World->GetTimeSeconds()) - WreckGameTime : T;
	const float Progress = Saturate(GameT / 2.0f);
	const float BarW = Sx(240);
	const float BX = W * 0.5f - BarW * 0.5f;
	const float BY = TextY + Sy(56);
	AddSkewRect(BX, BY, BarW, Sy(6), Sx(4), FLinearColor(0.f, 0.f, 0.f, 0.6f));
	AddSkewRect(BX, BY, BarW * Progress, Sy(6), Sx(4), FLinearColor::White);
	FlushTris();
	DrawTextAt(Str.Respawning, FontTiny, W * 0.5f, BY + Sy(22), WithA(FLinearColor::White, 0.85f), 0.5f, 0.5f, 1.f, false);
}

void AApexHUD::DrawFinished(EApexRacePhase Phase, const FApexRacerStanding* Me)
{
	if (Phase != EApexRacePhase::Finished || FinishedSince < 0.0)
	{
		return;
	}
	if (FinishText.IsEmpty() && Me && Me->Position > 0)
	{
		FinishText = FText::Format(LOCTEXT("FinishPlace", "{0} PLACE"), ApexUI::Ordinal(Me->Position));
	}
	const float T = float(Now - FinishedSince);
	const float In = ApexUI::EaseOutCubic(T / 0.35f);
	const int32 Pos = Me ? Me->Position : 0;
	const FLinearColor Col = ApexUI::PositionColor(Pos);
	const float Y = H * 0.3f;
	const float BandH = Sy(150) * In;

	AddRect(0.f, Y - BandH * 0.5f, W, BandH, FLinearColor(0.004f, 0.008f, 0.03f, 0.9f));
	AddRect(0.f, Y - BandH * 0.5f, W * In, Sy(4), Col);
	AddRect(W * (1.f - In), Y + BandH * 0.5f - Sy(4), W * In, Sy(4), Col);
	// Checkered strip sweeping across.
	const float CheckW = Sx(18);
	const int32 NumChecks = FMath::CeilToInt(W / CheckW) + 2;
	const float Scroll = FMath::Fmod(T * Sx(120), CheckW * 2.f);
	for (int32 i = 0; i < NumChecks; ++i)
	{
		const float X = float(i) * CheckW - Scroll;
		for (int32 Row = 0; Row < 2; ++Row)
		{
			if (((i + Row) & 1) == 0)
			{
				AddRect(X, Y + BandH * 0.5f + float(Row) * CheckW * 0.5f, CheckW, CheckW * 0.5f, WithA(FLinearColor::White, 0.8f * In));
			}
		}
	}
	FlushTris();

	const float Scale = 1.f + 0.3f * (1.f - ApexUI::EaseOutBack(T / 0.4f, 2.f));
	const int32 BadgeTex = (Pos >= 1 && Pos <= 8) ? TexPos1 + Pos - 1 : -1;
	if (HasTex(BadgeTex))
	{
		// FINISH on the left, the kit place badge slamming in on the right.
		DrawTextAt(Str.Finish, FontBanner, W * 0.5f - Sx(30), Y, WithA(FLinearColor::White, In), 1.f, 0.5f, Scale * 1.5f);
		const float BT = Saturate((T - 0.15f) / 0.25f);
		const float BScale = FMath::Lerp(2.2f, 1.25f, ApexUI::EaseOutBack(BT, 2.f));
		DrawTexCentered(BadgeTex, FVector2D(W * 0.5f + Sx(170), Y), BScale, WithA(FLinearColor::White, BT));
		const float Flash = BT > 0.f ? FMath::Exp(-(T - 0.15f) * 7.f) : 0.f;
		if (Flash > 0.02f)
		{
			DrawTexCentered(BadgeTex, FVector2D(W * 0.5f + Sx(170), Y), BScale, FLinearColor(3.f, 3.f, 3.f, 0.5f * Flash));
		}
		return;
	}
	DrawTextAt(Str.Finish, FontBanner, W * 0.5f, Y - Sy(22), WithA(FLinearColor::White, In), 0.5f, 0.5f, Scale * 1.3f);
	DrawTextAt(FinishText, FontMedium, W * 0.5f, Y + Sy(36), WithA(Col, In), 0.5f, 0.5f);
}

// =================================================================================================
// Pause menu + results (Slate overlays)
// =================================================================================================

void AApexHUD::AddOverlay(const TSharedRef<SWidget>& Widget, int32 ZOrder)
{
	UWorld* World = GetWorld();
	UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
	if (!Viewport && GEngine)
	{
		Viewport = GEngine->GameViewport;
	}
	if (Viewport)
	{
		Viewport->AddViewportWidgetContent(Widget, ZOrder);
	}
}

void AApexHUD::RemoveOverlay(const TSharedPtr<SWidget>& Widget)
{
	if (!Widget.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
	if (!Viewport && GEngine)
	{
		Viewport = GEngine->GameViewport;
	}
	if (Viewport)
	{
		Viewport->RemoveViewportWidgetContent(Widget.ToSharedRef());
	}
}

void AApexHUD::SetUIInput(TSharedPtr<SWidget> Focus)
{
	if (APlayerController* PC = GetOwningPlayerController())
	{
#if PLATFORM_IOS
		if (AApexPlayerController* ApexPC = Cast<AApexPlayerController>(PC)) { ApexPC->ResetMobileInput(); }
#endif
		FInputModeUIOnly Mode;
		Mode.SetWidgetToFocus(Focus);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		PC->SetInputMode(Mode);
		PC->bShowMouseCursor = true;
	}
	if (Focus.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocus(Focus, EFocusCause::SetDirectly);
	}
}

void AApexHUD::SetGameInput()
{
	if (APlayerController* PC = GetOwningPlayerController())
	{
		FInputModeGameOnly Mode;
		PC->SetInputMode(Mode);
		PC->bShowMouseCursor = false;
	}
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocusToGameViewport();
	}
}

void AApexHUD::DrawOnlineStatus(const FApexOnline& Net)
{
	if (Now >= RefreshOnlineAt)
	{
		RefreshOnlineAt = Now + 0.25;
		const int32 Ping = Net.PingMs();
		const FString Delay = Ping < 0 ? FString() : FString::Printf(TEXT("    /    %d MS"), Ping);
		OnlineLabel = FText::FromString(Net.Status().ToUpper() + Delay);
	}
	const float X = (W + SafeLeft - SafeRight) * 0.5f;
	const float Y = SafeTop + Sy(GetPhase() == EApexRacePhase::PreRace ? 56.f : 94.f);
	const float Scale = FMath::Min(1.f, Sx(600.f) / FMath::Max(1.f, float(MeasureText(OnlineLabel, FontSmall).X)));
	AddSkewRect(X - Sx(314.f), Y - Sy(20.f), Sx(628.f), Sy(40.f), Sx(10.f), WithA(ApexUI::HudNight, .76f));
	FlushTris();
	DrawTextAt(OnlineLabel, FontSmall, X, Y, Net.LiveRivals() > 0 ? ApexUI::Cyan : ApexUI::Gold, .5f, .5f, Scale);
}

void AApexHUD::UpdateOnlinePanel(const FApexOnline& Net, EApexRacePhase Phase, bool bHome)
{
	if (Net.IsFailed() || Net.IsComplete())
	{
		ShowResults();
		return;
	}
	if (bResultsOpen || bLeaving) { return; }
	// The shared clock can expire or record a finish with a menu still open.
	if (bHome && bPauseOpen) { ClosePause(); }
	if (bPauseOpen) { return; }
	if (bHome && bWaitingForGrid)
	{
		RemoveOverlay(OnlineOverlay);
		OnlineOverlay.Reset();
	}
	// The mobile driving overlay is hidden on the grid and after crossing the line.
	// Keep a route out while the other drivers load or finish.
	bWaitingForGrid = !bHome && Phase == EApexRacePhase::PreRace && Now - PhaseStartTime > 7.0 && Net.SecondsToStart() > 4.;
	if ((bWaitingForGrid || bHome) && !OnlineOverlay.IsValid())
	{
		// Keep focus on the same button as the server acknowledges the finish.
		const TWeakPtr<const FApexOnline> Session = Net.AsShared();
		const TAttribute<FText> Detail = TAttribute<FText>::CreateLambda([Session, bHome]()
		{
			const TSharedPtr<const FApexOnline> Race = Session.Pin();
			if (!Race) { return FText::GetEmpty(); }
			const FText Status = FText::FromString(Race->Status());
			if (!bHome)
			{
				return FText::Format(LOCTEXT("GridReady", "{0}\nThe 6s countdown starts when everyone is ready. Leaving forfeits your place."), Status);
			}
			const double Time = Race->TimeFor(Race->Slot());
			if (Time > 0.)
			{
				return FText::Format(LOCTEXT("FinishConfirmed", "{0}\nYour time of {1} is confirmed. You can leave now or stay for the results."), Status, ApexUI::FormatRaceTime(float(Time)));
			}
			if (Time < 0.) { return LOCTEXT("FinishDNF", "DNF. Stay for the results or leave the race."); }
			return FText::Format(LOCTEXT("FinishPending", "{0}\nWait for your time to be confirmed. Leaving now forfeits your race."), Status);
		});
		OnlineOverlay = ApexMenu::OnlinePanel(
			bHome ? LOCTEXT("OnlineWaiting", "AWAITING RESULTS") : LOCTEXT("DuelGrid", "ON THE GRID"), Detail,
			LOCTEXT("DuelLeave", "LEAVE RACE"), FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed));
		AddOverlay(OnlineOverlay.ToSharedRef(), 30);
		SetUIInput(OnlineOverlay);
	}
	else if (!bWaitingForGrid && !bHome && OnlineOverlay.IsValid())
	{
		RemoveOverlay(OnlineOverlay);
		OnlineOverlay.Reset();
		SetGameInput();
	}
}

void AApexHUD::TogglePause()
{
	if (PlayerOwner)
	{
		ApexMenu::NotePad(PlayerOwner->IsInputKeyDown(EKeys::Gamepad_Special_Right));   // the menu names the buttons in use
	}
	if (bResultsOpen || bLeaving)
	{
		return;
	}
	if (bPauseOpen)
	{
		ClosePause();
	}
	else
	{
		OpenPause();
	}
}

void AApexHUD::OpenPause()
{
	if (bPauseOpen)
	{
		return;
	}
	if (bLeaving)
	{
		return;
	}
	if (const UApexGameInstance* GI = UApexGameInstance::Get(this); GI && GI->Online().IsOnlineRace())
	{
		if (OnlineOverlay.IsValid() || bResultsOpen) { return; }
		FSimpleDelegate Reset;
#if PLATFORM_IOS
		if (GetPhase() == EApexRacePhase::Racing)
		{
			Reset = FSimpleDelegate::CreateWeakLambda(this, [this]()
			{
				ClosePause();
				if (AApexPlayerController* Driver = Cast<AApexPlayerController>(GetOwningPlayerController())) { Driver->ResetCar(); }
			});
		}
#endif
		OnlineOverlay = ApexMenu::OnlinePanel(LOCTEXT("DuelLive", "RACE IN PROGRESS"),
			LOCTEXT("DuelRun", "The clock keeps running. Leaving forfeits the race."),
			LOCTEXT("DuelLeave", "LEAVE RACE"), FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed),
			FSimpleDelegate::CreateUObject(this, &AApexHUD::ClosePause), Reset);
		AddOverlay(OnlineOverlay.ToSharedRef(), 30);
		SetUIInput(OnlineOverlay);
		bPauseOpen = true;
		return;
	}
	if (!PauseMenu.IsValid())
	{
		SAssignNew(PauseMenu, SApexPauseMenu)
			.WorldContext(this)
			.OnResume(FSimpleDelegate::CreateUObject(this, &AApexHUD::ClosePause))
#if PLATFORM_IOS
			.OnResetCar(FSimpleDelegate::CreateWeakLambda(this, [this]()
			{
				ClosePause();
				if (AApexPlayerController* Driver = Cast<AApexPlayerController>(GetOwningPlayerController()))
				{
					Driver->ResetCar();
				}
			}))
#endif
			.OnRestart(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnRestartPressed))
			.OnSettings(FSimpleDelegate::CreateUObject(this, &AApexHUD::OpenSettings))
			.OnQuit(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed));
	}
	PauseMenu->ResetForShow(GetPauseInfo());
	AddOverlay(PauseMenu.ToSharedRef(), 30);
	UGameplayStatics::SetGamePaused(this, true);
	SetUIInput(PauseMenu);
	bPauseOpen = true;
}

void AApexHUD::ClosePause()
{
	if (!bPauseOpen || bLeaving)
	{
		return;
	}
	if (OnlineOverlay.IsValid())
	{
		RemoveOverlay(OnlineOverlay);
		OnlineOverlay.Reset();
		SetGameInput();
		bPauseOpen = false;
		return;
	}
	RemoveOverlay(SettingsScreen);
	SettingsScreen.Reset();
	RemoveOverlay(PauseMenu);
	UGameplayStatics::SetGamePaused(this, false);
	SetGameInput();
	bPauseOpen = false;
}

FText AApexHUD::GetPauseInfo() const
{
	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	const AApexRaceGameState* GS = GetRaceState();
	const FApexRacerStanding* Me = GS ? GS->GetPlayerStanding() : nullptr;
	const FText Track = ApexCatalog::GetTrack(GI ? GI->GetSelectedTrack() : NAME_None).DisplayName;
	if (!Me)
	{
		return Track;
	}
	const int32 Laps = FMath::Max(1, GS->TotalLaps);
	return FText::Format(LOCTEXT("PauseInfo", "{0}  ·  LAP {1}/{2}  ·  {3} OF {4}"), Track, FText::AsNumber(FMath::Clamp(Me->Lap + 1, 1, Laps)), FText::AsNumber(Laps),
		ApexUI::Ordinal(FMath::Max(1, Me->Position)), FText::AsNumber(GS->Standings.Num()));
}

void AApexHUD::OpenSettings()
{
	if (!bPauseOpen || bLeaving || SettingsScreen.IsValid())
	{
		return;
	}
	RemoveOverlay(PauseMenu);
	SAssignNew(SettingsScreen, SApexMenuRoot)
		.GameInstance(UApexGameInstance::Get(this))
		.WorldContext(this)
		.InitialScreen(EApexMenuScreen::Settings)
		.OnClose(FSimpleDelegate::CreateUObject(this, &AApexHUD::CloseSettings));
	AddOverlay(SettingsScreen.ToSharedRef(), 30);
	SetUIInput(SettingsScreen);
}

void AApexHUD::CloseSettings()
{
	if (!SettingsScreen.IsValid() || !bPauseOpen)
	{
		return;
	}
	RemoveOverlay(SettingsScreen);
	SettingsScreen.Reset();
	PauseMenu->ResetForShow(GetPauseInfo(), SApexPauseMenu::ItemSettings);
	AddOverlay(PauseMenu.ToSharedRef(), 30);
	SetUIInput(PauseMenu);
}

// =================================================================================================
// Covers
// =================================================================================================

void AApexHUD::ShowCover(bool bAnimateIn, bool bTrack, const FText& Kicker, const FText& Title)
{
	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	const FApexTrackInfo& Info = ApexCatalog::GetTrack(GI ? GI->GetSelectedTrack() : NAME_None);
	RemoveOverlay(Cover);
	SAssignNew(Cover, SApexLoadingCover)
		.Track(bTrack ? Info.Id : NAME_None)
		.Kicker(Kicker)
		.Title(Title.IsEmpty() ? Info.DisplayName : Title)
		.TipIndex(GI ? GI->GetLoadingTip() : 0)
		.bAnimateIn(bAnimateIn);
	AddOverlay(Cover.ToSharedRef(), 100);
	CoverSince = FPlatformTime::Seconds();
}

void AApexHUD::TickCover()
{
	if (Leaving != ELeave::None)
	{
		// The cover has to be on screen, not only on its way: from here on the last frame stands still.
		if (!Cover.IsValid() || Cover->IsOpaque() || FPlatformTime::Seconds() - CoverSince > 1.0)
		{
			const ELeave Where = Leaving;
			Leaving = ELeave::None;
			UGameplayStatics::SetGamePaused(this, false);
			SetGameInput();
			AApexRaceGameMode* GM = GetRaceMode();
			UApexGameInstance* GI = UApexGameInstance::Get(this);
			if (Where == ELeave::Restart)
			{
				if (GM) { GM->RestartRace(); }
				else if (GI) { GI->StartRace(); }
			}
			else if (GM) { GM->QuitToMenu(); }
			else if (GI) { GI->ReturnToMenu(); }
		}
		return;
	}
	if (!Cover.IsValid() || bLeaving)
	{
		return;
	}
	if (bCovered)
	{
		// The race game mode holds the flyby behind a black camera fade until its textures are in (apex.Race.Curtain).
		// The cover is what the player sees meanwhile; both go up together.
		const APlayerController* PC = GetOwningPlayerController();
		const APlayerCameraManager* Cam = PC ? PC->PlayerCameraManager : nullptr;
		const bool bBlack = Cam && Cam->bEnableFading && Cam->FadeAmount > 0.995f;
		if (++CoverFrames >= 6 && (!bBlack || FPlatformTime::Seconds() - CoverSince > 20.0))
		{
			UE_LOG(LogApex, Display, TEXT("ApexHUD: cover off after %d frames, %.2f s"), CoverFrames, FPlatformTime::Seconds() - CoverSince);
			bCovered = false;
			Cover->Leave();
		}
	}
	else if (Cover->IsGone())
	{
		RemoveOverlay(Cover);
		Cover.Reset();
	}
}

void AApexHUD::BeginLeave(ELeave Where)
{
	if (bLeaving)
	{
		return;
	}
	bLeaving = true;
	Leaving = Where;
	switch (Where)
	{
	case ELeave::Restart:
		ShowCover(true, true, LOCTEXT("CoverRestart", "RESTART"), FText::GetEmpty());
		break;
	case ELeave::NextRace:
		if (UApexGameInstance* GI = UApexGameInstance::Get(this))
		{
			GI->PrepareNextRace();
			if (ApexCareer::Valid(GI->ActiveEvent()))
			{
				ShowCover(true, false, LOCTEXT("TourLoad", "LOADING"), LOCTEXT("TourCover", "CAMPAIGN"));
				break;
			}
		}
		ShowCover(true, true, LOCTEXT("CoverNext", "NEXT RACE"), FText::GetEmpty());
		break;
	default:
	{
		const UApexGameInstance* GI = UApexGameInstance::Get(this);
		ShowCover(true, false, LOCTEXT("CoverKicker", "LOADING"), GI && GI->Online().IsOnlineRace()
			? LOCTEXT("DuelReturn", "ONLINE") : LOCTEXT("CoverGarage", "GARAGE"));
		break;
	}
	}
}

void AApexHUD::BuildResultRows(TArray<FApexResultRow>& OutRows, uint32& OutHash) const
{
	OutRows.Reset();
	OutHash = 2166136261u;
	const AApexRaceGameState* GS = GetRaceState();
	if (!GS)
	{
		return;
	}
	OutRows.Reserve(GS->Standings.Num());
	for (const FApexRacerStanding& St : GS->Standings)
	{
		FApexResultRow& Row = OutRows.AddDefaulted_GetRef();
		const AApexVehicle* Veh = St.Vehicle.Get();
		Row.Position = St.Position;
		Row.Name = !St.DisplayName.IsEmpty() ? St.DisplayName : (Veh ? Veh->RacerName : FText::GetEmpty());
		Row.bPlayer = St.bIsPlayer;
		Row.bFinished = St.bFinished;
		Row.FinishTime = St.FinishTime;
		Row.BestLap = St.BestLap;
		Row.Takedowns = St.Takedowns;
		Row.Score = St.Score;
		Row.Color = Veh ? Veh->GetPaint() : FLinearColor::White;

		const uint32 Mix[4] = { uint32(St.Position), St.bFinished ? 1u : 0u, uint32(FMath::RoundToInt(St.FinishTime * 100.f)), uint32(St.Takedowns) };
		for (uint32 M : Mix)
		{
			OutHash = (OutHash ^ M) * 16777619u;
		}
	}
	OutRows.Sort([](const FApexResultRow& L, const FApexResultRow& R) { return L.Position < R.Position; });
}

FApexRaceResult AApexHUD::GatherResult() const
{
	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	if (GI && GI->LastResult.bValid)
	{
		return GI->LastResult;
	}
	// Not submitted yet: show what we know from the standings.
	FApexRaceResult R;
	const AApexRaceGameState* GS = GetRaceState();
	if (const FApexRacerStanding* Me = GS ? GS->GetPlayerStanding() : nullptr)
	{
		R.Position = Me->Position;
		R.NumRacers = GS->Standings.Num();
		R.TotalTime = Me->FinishTime;
		R.BestLap = Me->BestLap;
		R.Takedowns = Me->Takedowns;
		R.Score = Me->Score;
	}
	if (GI)
	{
		R.TrackId = GI->GetSelectedTrack();
	}
	return R;
}

void AApexHUD::ShowResults()
{
	if (bResultsOpen || bLeaving)
	{
		return;
	}
	if (const UApexGameInstance* OwnerGI = UApexGameInstance::Get(this); OwnerGI && OwnerGI->Online().IsOnlineRace())
	{
		const FApexOnline& Net = OwnerGI->Online();
		if (!Net.IsComplete() && !Net.IsFailed()) { return; }
		RemoveOverlay(OnlineOverlay);
		bPauseOpen = false;
		bResultsOpen = true;
		OnlineOverlay = ApexMenu::OnlineResults(Net, FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed));
		AddOverlay(OnlineOverlay.ToSharedRef(), 110); // an error must remain actionable even behind the loading cover
		SetUIInput(OnlineOverlay);
		return;
	}
	if (bPauseOpen)
	{
		ClosePause();
	}

	TArray<FApexResultRow> Rows;
	uint32 Hash = 0;
	BuildResultRows(Rows, Hash);
	ResultsHash = Hash;

	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	const FApexRaceResult Result = GatherResult();
	ResultsCreditsShown = Result.CreditsEarned;
	const FText TrackName = ApexCatalog::GetTrack(GI ? GI->GetSelectedTrack() : NAME_None).DisplayName;

	SAssignNew(ResultsScreen, SApexResultsScreen)
		.WorldContext(this)
		.TrackName(TrackName)
		.Result(Result)
		.TotalCredits(GI ? GI->GetCredits() : 0)
		.Rows(Rows)
		.OnRestart(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnRestartPressed))
		.OnGarage(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed))
		.OnNextRace(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnNextRacePressed));
	AddOverlay(ResultsScreen.ToSharedRef(), 20);
	SetUIInput(ResultsScreen);
	bResultsOpen = true;
	NextResultsRefresh = Now + 0.5;
}

#if !UE_BUILD_SHIPPING
void AApexHUD::ScriptResultKey(const FKey& Key)
{
	if (!ResultsScreen.IsValid()) { return; }
	ResultsScreen->Tick(ResultsScreen->GetCachedGeometry(), FPlatformTime::Seconds(), .7f);
	ResultsScreen->OnKeyDown(ResultsScreen->GetCachedGeometry(), FKeyEvent(Key, FModifierKeysState(), 0u, false, 0u, 0u));
	if (bLeaving)
	{
		for (int32 i = 0; i < 6 && Cover.IsValid(); ++i) { Cover->Tick(Cover->GetCachedGeometry(), FPlatformTime::Seconds(), .05f); }
		TickCover();
	}
}
#endif

void AApexHUD::RefreshResults()
{
	if (!ResultsScreen.IsValid() || Now < NextResultsRefresh)
	{
		return;
	}
	NextResultsRefresh = Now + 0.5;  // AI keep finishing behind the results; refresh twice a second

	TArray<FApexResultRow> Rows;
	uint32 Hash = 0;
	BuildResultRows(Rows, Hash);
	if (Hash != ResultsHash)
	{
		ResultsHash = Hash;
		ResultsScreen->SetRows(Rows);
	}
	const FApexRaceResult Result = GatherResult();
	if (Result.CreditsEarned != ResultsCreditsShown)
	{
		ResultsCreditsShown = Result.CreditsEarned;
		const UApexGameInstance* GI = UApexGameInstance::Get(this);
		ResultsScreen->SetResult(Result, GI ? GI->GetCredits() : 0);
	}
}

void AApexHUD::OnRestartPressed()
{
	BeginLeave(ELeave::Restart);
}

void AApexHUD::OnGaragePressed()
{
	BeginLeave(ELeave::Garage);
}

void AApexHUD::OnNextRacePressed()
{
	BeginLeave(ELeave::NextRace);
}

#undef LOCTEXT_NAMESPACE
