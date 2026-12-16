#include "ApexHUD.h"
#include "ApexVehicle.h"
#include "ApexTrack.h"
#include "ApexRaceGameMode.h"
#include "ApexRaceGameState.h"
#include "ApexGameInstance.h"
#include "ApexCatalog.h"
#include "ApexUIStyle.h"
#include "ApexMenuWidgets.h"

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

#define LOCTEXT_NAMESPACE "ApexHUD"

namespace
{
	TAutoConsoleVariable<int32> CVarHudDemo(
		TEXT("apex.HUD.Demo"), 0,
		TEXT("HUD self-test: 1 = cycle fake callouts, chips, banners, place changes, a linked drift chain and a wrong-way warning ")
		TEXT("during the race (display only: no score, no gameplay effect)."));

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

	FORCEINLINE float Saturate(float X) { return FMath::Clamp(X, 0.f, 1.f); }

	/** Clip segment AB (relative to circle centre) to a circle of radius R. False if fully outside. */
	bool ClipToCircle(FVector2D& PA, FVector2D& PB, double R)
	{
		const double R2 = R * R;
		const bool bAIn = PA.SizeSquared() <= R2;
		const bool bBIn = PB.SizeSquared() <= R2;
		if (bAIn && bBIn)
		{
			return true;
		}
		const FVector2D D = PB - PA;
		const double Qa = D.SizeSquared();
		if (Qa < 1e-6)
		{
			return false;
		}
		const double Qb = 2.0 * FVector2D::DotProduct(PA, D);
		const double Qc = PA.SizeSquared() - R2;
		const double Disc = Qb * Qb - 4.0 * Qa * Qc;
		if (Disc <= 0.0)
		{
			return false;
		}
		const double Sq = FMath::Sqrt(Disc);
		const double T0 = FMath::Max((-Qb - Sq) / (2.0 * Qa), 0.0);
		const double T1 = FMath::Min((-Qb + Sq) / (2.0 * Qa), 1.0);
		if (T0 >= T1)
		{
			return false;
		}
		const FVector2D NewA = PA + D * T0;
		PB = PA + D * T1;
		PA = NewA;
		return true;
	}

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

	AsciiText.SetNum(128);
	for (int32 C = 32; C < 127; ++C)
	{
		AsciiText[C] = FText::AsCultureInvariant(FString::Chr(TCHAR(C)));
	}
	BuildStrings();

	TriBatch.Reserve(4096);
	TexTriBatch.Reserve(128);
	LoadKit();
	MapPoints.Reserve(256);
	MapScratch.Reserve(256);

	// Deterministic speed-line layout; animation is pure maths after this (no per-frame RNG or allocation).
	FRandomStream Rng(0x5EED);
	for (int32 i = 0; i < NumSpeedLines; ++i)
	{
		LineAngle[i] = (float(i) + Rng.FRandRange(-0.4f, 0.4f)) / float(NumSpeedLines) * 2.f * PI;
		LinePhase[i] = Rng.FRand();
		LineSpeed[i] = Rng.FRandRange(0.9f, 1.8f);
		LineLen[i] = Rng.FRandRange(0.12f, 0.32f);
	}

	PhaseStartTime = 0.0;
	bFirstFrame = true;
}

void AApexHUD::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnbindAll();
	RemoveOverlay(PauseMenu);
	RemoveOverlay(ResultsScreen);
	PauseMenu.Reset();
	ResultsScreen.Reset();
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
		TEXT("speedometer/T_UI_HUD_Speedo_Ring"), TEXT("speedometer/T_UI_HUD_Speedo_Ticks_Off"), TEXT("speedometer/T_UI_HUD_Speedo_Ticks_On"),
		TEXT("speedometer/T_UI_HUD_Speedo_Needle"), TEXT("speedometer/T_UI_HUD_Speedo_Hub"),
		TEXT("nitro/T_UI_HUD_Nitro_Frame"), TEXT("nitro/T_UI_HUD_Nitro_Fill_T1"), TEXT("nitro/T_UI_HUD_Nitro_Fill_T2"), TEXT("nitro/T_UI_HUD_Nitro_Fill_T3"),
		TEXT("nitro/T_UI_HUD_Nitro_Glow_T1"), TEXT("nitro/T_UI_HUD_Nitro_Glow_T2"), TEXT("nitro/T_UI_HUD_Nitro_Glow_T3"),
		TEXT("position/T_UI_HUD_Position_1"), TEXT("position/T_UI_HUD_Position_2"), TEXT("position/T_UI_HUD_Position_3"), TEXT("position/T_UI_HUD_Position_4"),
		TEXT("position/T_UI_HUD_Position_5"), TEXT("position/T_UI_HUD_Position_6"), TEXT("position/T_UI_HUD_Position_7"), TEXT("position/T_UI_HUD_Position_8"),
		TEXT("position/T_UI_HUD_Position_Blank"),
		TEXT("lap/T_UI_HUD_LapFrame"),
		TEXT("minimap/T_UI_HUD_Minimap_Frame"), TEXT("minimap/T_UI_HUD_Minimap_Player"), TEXT("minimap/T_UI_HUD_Minimap_Rival"), TEXT("minimap/T_UI_HUD_Minimap_Target"),
		TEXT("popups/T_UI_Popup_NearMiss"), TEXT("popups/T_UI_Popup_Takedown"), TEXT("popups/T_UI_Popup_Drift"), TEXT("popups/T_UI_Popup_PerfectNitro"),
		TEXT("popups/T_UI_Popup_Airtime"), TEXT("popups/T_UI_Popup_BarrelRoll"), TEXT("popups/T_UI_Popup_Ribbon_Blank"),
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
	Str.ShockReady = LOCTEXT("ShockReady", "SHOCKWAVE READY");
	Str.Tap = LOCTEXT("Tap", "TAP NOW!");
	Str.Perfect = LOCTEXT("PerfectTier", "PERFECT");
	Str.Burning = LOCTEXT("Burning", "BOOST");
	Str.Shockwave = LOCTEXT("ShockwaveTier", "SHOCKWAVE");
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
		{ EApexFont::Display, 70.f },  // FontSpeed
		{ EApexFont::Display, 40.f },  // FontTime
		{ EApexFont::Display, 62.f },  // FontPosition
		{ EApexFont::Display, 46.f },  // FontBanner
		{ EApexFont::Display, 30.f },  // FontPopup
		{ EApexFont::Display, 26.f },  // FontMedium
		{ EApexFont::Bold, 15.f },     // FontSmall
		{ EApexFont::Bold, 11.f },     // FontTiny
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

	if (!CanvasFont)
	{
		// RobotoDistanceField is an offline (pre-baked) distance-field font: scales cleanly and avoids the runtime font cache.
		UFont* DF = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/RobotoDistanceField.RobotoDistanceField"));
		if (!DF && GEngine)
		{
			DF = GEngine->GetLargeFont();
		}
		if (DF && DF->FontCacheType == EFontCacheType::Offline && DF->GetMaxCharHeight() > 1.f)
		{
			CanvasFont = DF;
		}
	}

	for (int32 F = 0; F < FontNum; ++F)
	{
		// Rasterise at the real pixel size (crisp at any resolution); Item.Scale is only used for animation.
		const int32 Size = FMath::Max(6, FMath::RoundToInt(Defs[F].Size * S));
		FApexHudFont& Font = Fonts[F];
		Font.Info = ApexUI::Font(Defs[F].Face, Size);
		Font.DigitAdvance = 0.f;
		Font.CanvasScale = 0.f;
		for (int32 C = 0; C < 128; ++C)
		{
			Font.Advance[C] = 0.f;
		}
		if (CanvasFont)
		{
			// Slate sizes are points at 96 dpi; a line is about 1.33 px per point.
			const float Native = CanvasFont->GetMaxCharHeight();
			Font.CanvasScale = (float(Size) * 1.33f) / Native;
			// Measure with the advances the Canvas really draws with, so centring and right-alignment are exact.
			for (int32 C = 32; C < 127; ++C)
			{
				float GlyphW = 0.f, GlyphH = 0.f;
				CanvasFont->GetCharSize(TCHAR(C), GlyphW, GlyphH);
				Font.Advance[C] = GlyphW * Font.CanvasScale;
			}
			Font.Height = Native * Font.CanvasScale;
		}
		else if (Measure.IsValid())
		{
			for (int32 C = 32; C < 127; ++C)
			{
				const FVector2D Sz(Measure->Measure(AsciiText[C].ToString(), Font.Info)); // UE-API-CHECK: FSlateFontMeasure::Measure return type (FVector2D/FVector2f)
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
		}
		BoundVehicle = Current;
		if (Current)
		{
			Current->OnScoreEvent.AddUniqueDynamic(this, &AApexHUD::HandleScoreEvent);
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
	MapScratch.SetNumUninitialized(N);
	MapColor = ApexCatalog::GetTrack(Track->GetTrackId()).ThemeColor;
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

void AApexHUD::PushPopup(const FText& Text, FLinearColor Color, float Scale)
{
	PushCallout(-1, Text, FText::GetEmpty(), Color, Scale, EApexScoreEvent::None);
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
	P.Text = Text;
	P.Sub = FText::GetEmpty();
	P.Color = Color;
	P.Scale = FMath::Clamp(Scale, 0.6f, 1.4f);
	P.Age = 0.f;
	P.Life = 1.7f;
	P.Y = 156.f;
	P.Punch = 0.f;
	P.Banner = -1;
	P.bMinor = true;
	P.Tag = Tag;
}

void AApexHUD::PushCallout(int32 Banner, const FText& Text, const FText& Sub, const FLinearColor& Color, float Scale, EApexScoreEvent Tag)
{
	if (Text.IsEmpty() && !HasTex(Banner))
	{
		return;
	}
	const float BaseYD = 262.f;
	// Shift everything down one slot; the oldest falls off the end.
	const int32 Keep = FMath::Min(NumPopups, MaxPopups - 1);
	for (int32 i = Keep; i > 0; --i)
	{
		Popups[i] = Popups[i - 1];
	}
	NumPopups = Keep + 1;

	FApexHudPopup& P = Popups[0];
	P.Text = Text;
	P.Sub = Sub;
	P.Color = Color;
	P.Scale = FMath::Clamp(Scale, 0.7f, 1.5f);
	P.Age = 0.f;
	P.Life = 1.75f + 0.4f * FMath::Max(0.f, P.Scale - 1.f);
	P.Y = BaseYD;
	P.Punch = 0.f;
	P.Banner = HasTex(Banner) ? Banner : -1;
	P.bMinor = false;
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
	LastEvent = Event;
	LastEventValue = Value;
	LastEventTime = Now;
	bLastEventFromRace = bFromRace;

	FNumberFormattingOptions OneDecimal;
	OneDecimal.MinimumFractionalDigits = 1;
	OneDecimal.MaximumFractionalDigits = 1;

	switch (Event)
	{
	case EApexScoreEvent::NearMiss:
	{
		NearMissChain = (Now - LastNearMissTime < 2.5) ? NearMissChain + 1 : 1;
		LastNearMissTime = Now;
		const FText Sub = NearMissChain > 1
			? FText::Format(LOCTEXT("NearMissChainSub", "x{0} CHAIN   +150"), FText::AsNumber(NearMissChain))
			: LOCTEXT("NearMissSub", "+150");
		// Chain into the live near-miss callout instead of stacking a new one.
		for (int32 i = 0; i < NumPopups; ++i)
		{
			FApexHudPopup& P = Popups[i];
			if (P.Tag == EApexScoreEvent::NearMiss && P.Age < P.Life - 0.3f)
			{
				P.Sub = Sub;
				P.Age = FMath::Min(P.Age, 0.25f);
				P.Punch = 1.f;
				P.Scale = FMath::Min(0.9f + 0.06f * float(NearMissChain), 1.25f);
				return;
			}
		}
		PushCallout(TexPopNearMiss, LOCTEXT("NearMiss", "NEAR MISS"), Sub, ApexUI::HudCyan, 0.9f, EApexScoreEvent::NearMiss);
		break;
	}
	case EApexScoreEvent::Takedown:
		PushCallout(TexPopTakedown, LOCTEXT("Takedown", "TAKEDOWN!"), LOCTEXT("TakedownSub", "+500"), ApexUI::HudMagenta, 1.2f, Event);
		TakedownFlashTime = Now;
		break;
	case EApexScoreEvent::KnockdownCombo:
	{
		const int32 Combo = FMath::RoundToInt(Value);
		if (Combo >= 2)
		{
			PushCallout(-1, FText::Format(LOCTEXT("Knockdown", "KNOCKDOWN x{0}"), FText::AsNumber(Combo)),
				FText::Format(LOCTEXT("KnockdownSub", "+{0}"), FText::AsNumber(250 * (Combo - 1))), ApexUI::Gold, 1.3f, Event);
			TakedownFlashTime = Now;
		}
		break;
	}
	case EApexScoreEvent::Drift:
		if (Value >= 1.f)
		{
			PushCallout(TexPopDrift, LOCTEXT("DriftPopup", "DRIFT"), FText::Format(LOCTEXT("DriftSub", "+{0}"), FText::AsNumber(FMath::RoundToInt(Value))),
				ApexUI::HudViolet, FMath::Clamp(0.9f + Value / 10000.f, 0.9f, 1.3f), Event);
		}
		break;
	case EApexScoreEvent::BarrelRoll:
		PushCallout(TexPopBarrel, LOCTEXT("BarrelRoll", "BARREL ROLL!"), LOCTEXT("BarrelRollSub", "+400"), ApexUI::HudMagenta, 1.2f, Event);
		break;
	case EApexScoreEvent::FlatSpin:
		PushCallout(-1, LOCTEXT("FlatSpin", "FLAT SPIN!"), LOCTEXT("FlatSpinSub", "+300"), ApexUI::Gold, 1.1f, Event);
		break;
	case EApexScoreEvent::BigAir:
		PushCallout(TexPopAirtime, LOCTEXT("BigAir", "BIG AIR"),
			FText::Format(LOCTEXT("BigAirSub", "{0}s   +{1}"), FText::AsNumber(Value, &OneDecimal), FText::AsNumber(FMath::RoundToInt(Value * 100.f))),
			ApexUI::HudAmber, 1.05f, Event);
		break;
	case EApexScoreEvent::PerfectNitro:
		PushCallout(TexPopPerfect, LOCTEXT("PerfectNitro", "PERFECT NITRO"), LOCTEXT("PerfectNitroSub", "+100"), ApexUI::HudNitro, 1.05f, Event);
		PerfectFlashTime = Now;
		break;
	case EApexScoreEvent::Shockwave:
		PushCallout(-1, LOCTEXT("Shockwave", "SHOCKWAVE!"), LOCTEXT("ShockwaveSub", "+250"), ApexUI::HudMagenta, 1.3f, Event);
		if (Now - ShockTime > 0.5)
		{
			ShockTime = Now;
		}
		break;
	case EApexScoreEvent::Overtake:
		PushTaggedPopup(FText::Format(LOCTEXT("Overtake", "OVERTAKE  +{0}"), FText::AsNumber(Value > 0.f ? FMath::RoundToInt(Value) : 50)), ApexUI::Success, 1.f, Event);
		break;
	case EApexScoreEvent::Shortcut:
		PushTaggedPopup(FText::Format(LOCTEXT("Shortcut", "SHORTCUT  +{0}"), FText::AsNumber(Value > 0.f ? FMath::RoundToInt(Value) : 200)), ApexUI::HudCyan, 1.f, Event);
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

void AApexHUD::DrawHUD()
{
	Super::DrawHUD();
	UWorld* World = GetWorld();
	if (!Canvas || !World || bLeaving)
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
		const float RealDelta = bPauseOpen ? 0.f : FMath::Clamp(float(RT - LastRealTime), 0.f, 0.5f);
		Now += RealDelta;
		Dt = FMath::Min(RealDelta, 0.1f);
	}
	bFirstFrame = false;
	LastRealTime = RT;

	W = Canvas->ClipX;
	H = Canvas->ClipY;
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

	UpdateRaceState(Me, Phase, TotalLaps);
	UpdateWrongWay(V, Me, Phase);
	TickDemo(Phase);

	if (bResultsOpen)
	{
		RefreshResults();
		return;  // the results screen covers everything
	}
	// Safety net: the game mode normally calls ShowResults ~8 s after the finish.
	if (!bPauseOpen && Phase == EApexRacePhase::Finished && FinishedSince > 0.0 && Now - FinishedSince > 12.0)
	{
		ShowResults();
		return;
	}

	TriBatch.Reset();

	if (V)
	{
		DrawSpeedLines(V);
		DrawScreenFlashes(V);
	}
	DrawPreRace(Phase);
	if (Phase != EApexRacePhase::PreRace)
	{
		DrawPositionBlock(Me, NumRacers, TotalLaps);
		DrawTimeBlock(Me, RaceTime);
		DrawProgressBar(Me, TotalLaps);
		if (V)
		{
			DrawMinimap(V);
			DrawSpeedo(V);
			DrawNitro(V);
			DrawDriftAndAir(V);
		}
	}
	DrawPopups();
	DrawMinorPopups();
	DrawBanner();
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
	AddTri(PA, PB, PC, Col, Col, Col);
	AddTri(PA, PC, PD, Col, Col, Col);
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
		AddQuadGradient(Center + D0 * InnerR, Center + D0 * OuterR, Center + D1 * OuterR, Center + D1 * InnerR, C0, C0, C1, C1);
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

void AApexHUD::DrawTexWedge(int32 Id, const FVector2D& Center, float Scale, float StartDeg, float EndDeg, const FLinearColor& Tint)
{
	if (!Canvas || !HasTex(Id) || EndDeg <= StartDeg + 0.01f)
	{
		return;
	}
	const FVector2D Size = TexSize(Id, Scale);
	const float Radius = float(Size.X) * 0.5f;
	const int32 Steps = FMath::Clamp(FMath::CeilToInt((EndDeg - StartDeg) / 5.f), 1, 72);
	const float Step = (EndDeg - StartDeg) / float(Steps);
	const FVector2D CenterUV(0.5, 0.5);
	auto PointAt = [&](float Deg, FVector2D& OutPos, FVector2D& OutUV)
	{
		const float Rad = FMath::DegreesToRadians(Deg);
		const FVector2D Dir(FMath::Sin(Rad), -FMath::Cos(Rad));  // 0 deg = up, clockwise
		OutPos = Center + Dir * (Radius / FMath::Cos(FMath::DegreesToRadians(Step * 0.5f)));
		OutUV = CenterUV + Dir * (0.5 / FMath::Cos(FMath::DegreesToRadians(Step * 0.5f)));
	};
	TexTriBatch.Reset();
	FVector2D PrevPos, PrevUV;
	PointAt(StartDeg, PrevPos, PrevUV);
	for (int32 i = 1; i <= Steps; ++i)
	{
		FVector2D NextPos, NextUV;
		PointAt(StartDeg + Step * float(i), NextPos, NextUV);
		FCanvasUVTri& T = TexTriBatch.AddDefaulted_GetRef();
		T.V0_Pos = Center;
		T.V1_Pos = PrevPos;
		T.V2_Pos = NextPos;
		T.V0_UV = CenterUV;
		T.V1_UV = PrevUV;
		T.V2_UV = NextUV;
		T.V0_Color = Tint;
		T.V1_Color = Tint;
		T.V2_Color = Tint;
		PrevPos = NextPos;
		PrevUV = NextUV;
	}
	FCanvasTriangleItem Item(TexTriBatch, Kit[Id]->GetResource());
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
	TexTriBatch.Reset();
}

FVector2D AApexHUD::MeasureText(const FText& Text, int32 Font) const
{
	const FApexHudFont& F = Fonts[FMath::Clamp(Font, 0, FontNum - 1)];
	if (CanvasFont && F.CanvasScale > 0.f)
	{
		const FString TextStr = Text.ToString();
		float TextW = 0.f;
		for (const TCHAR Ch : TextStr)
		{
			const int32 C = int32(Ch);
			if (C >= 32 && C < 127)
			{
				TextW += F.Advance[C];
			}
			else
			{
				float GlyphW = 0.f, GlyphH = 0.f;
				CanvasFont->GetCharSize(Ch, GlyphW, GlyphH);
				TextW += GlyphW * F.CanvasScale;
			}
		}
		return FVector2D(TextW, F.Height);
	}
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
	// UE-API-CHECK: FCanvasTextItem(FVector2D, FText, FSlateFontInfo, FLinearColor) ctor (runtime-font path)
	FCanvasTextItem Item(FVector2D(X - Size.X * AlignX, Y - Size.Y * AlignY), Text, F.Info, Color);
	Item.Scale = FVector2D(Scale, Scale);
	if (CanvasFont && F.CanvasScale > 0.f)
	{
		Item.Font = CanvasFont;
		Item.SlateFontInfo.Reset();
		Item.Scale = FVector2D(Scale * F.CanvasScale, Scale * F.CanvasScale);
		Item.BlendMode = CanvasFont->ImportOptions.bUseDistanceFieldAlpha ? SE_BLEND_MaskedDistanceField : SE_BLEND_Translucent;
	}
	if (bShadow)
	{
		Item.EnableShadow(FLinearColor(0.f, 0.f, 0.02f, 0.75f * Color.A), FVector2D(2.f, 2.f) * S);
	}
	Canvas->DrawItem(Item);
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
	if (!Canvas || !Text || Color.A <= 0.004f || AsciiText.Num() < 128)
	{
		return 0.f;
	}
	const FApexHudFont& F = Fonts[FMath::Clamp(Font, 0, FontNum - 1)];
	const float TotalW = MeasureAscii(Text, Font, Scale);
	float PX = X - TotalW * AlignX;
	const float PY = Y - F.Height * Scale * AlignY;
	const FLinearColor ShadowCol(0.f, 0.f, 0.02f, 0.75f * Color.A);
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
			FCanvasTextItem Item(FVector2D(PX + Off, PY), AsciiText[C], F.Info, Color);
			Item.Scale = FVector2D(Scale, Scale);
			if (CanvasFont && F.CanvasScale > 0.f)
			{
				Item.Font = CanvasFont;
				Item.SlateFontInfo.Reset();
				Item.Scale = FVector2D(Scale * F.CanvasScale, Scale * F.CanvasScale);
				Item.BlendMode = CanvasFont->ImportOptions.bUseDistanceFieldAlpha ? SE_BLEND_MaskedDistanceField : SE_BLEND_Translucent;
			}
			if (bShadow)
			{
				Item.EnableShadow(ShadowCol, FVector2D(2.f, 2.f) * S);
			}
			Canvas->DrawItem(Item);
		}
		PX += Adv;
	}
	return TotalW;
}

// =================================================================================================
// Draw passes
// =================================================================================================

void AApexHUD::DrawSpeedLines(AApexVehicle* V)
{
	const float Speed = V->GetSpeedKmh();
	const EApexNitroTier Tier = V->GetNitroTier();
	float Target = Saturate((Speed - 250.f) / 110.f);
	switch (Tier)
	{
	case EApexNitroTier::Normal:    Target = FMath::Max(Target, 0.55f); break;
	case EApexNitroTier::Perfect:   Target = FMath::Max(Target, 0.8f); break;
	case EApexNitroTier::Shockwave: Target = 1.f; break;
	default: break;
	}
	if (V->IsWrecked())
	{
		Target = 0.f;
	}
	SpeedLineAmt = FMath::FInterpTo(SpeedLineAmt, Target, Dt, Target > SpeedLineAmt ? 6.f : 3.f);
	if (SpeedLineAmt < 0.02f)
	{
		return;
	}

	FLinearColor Tint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Cyan, 0.35f);
	if (Tier == EApexNitroTier::Normal) { Tint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Orange, 0.4f); }
	else if (Tier == EApexNitroTier::Perfect) { Tint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::NitroBlue, 0.6f); }
	else if (Tier == EApexNitroTier::Shockwave) { Tint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Magenta, 0.6f); }

	const FVector2D C(W * 0.5f, H * 0.5f);
	const float HX = W * 0.5f;
	const float HY = H * 0.5f;
	const float Width = (1.5f + 3.f * SpeedLineAmt) * S;
	for (int32 i = 0; i < NumSpeedLines; ++i)
	{
		const float Rate = LineSpeed[i] * (0.6f + SpeedLineAmt * 1.4f);
		const float T = FMath::Frac(LinePhase[i] + float(Now) * Rate);
		const FVector2D Dir(FMath::Cos(LineAngle[i]), FMath::Sin(LineAngle[i]));
		const float ROut = 1.18f - 0.5f * T;
		const float RIn = FMath::Max(ROut - LineLen[i] * (0.4f + 0.6f * SpeedLineAmt), 0.58f);
		if (ROut <= RIn + 0.01f)
		{
			continue;
		}
		const float Alpha = SpeedLineAmt * FMath::Sin(PI * T) * 0.55f;
		const FVector2D POut(C.X + Dir.X * HX * ROut, C.Y + Dir.Y * HY * ROut);
		const FVector2D PIn(C.X + Dir.X * HX * RIn, C.Y + Dir.Y * HY * RIn);
		const FVector2D N(-Dir.Y * Width, Dir.X * Width);
		AddTri(POut + N, POut - N, PIn, Premul(Tint, Alpha), Premul(Tint, Alpha), Premul(Tint, 0.f));
	}
	FlushTris(SE_BLEND_Additive);
}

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

	// Constant tier glow at the screen edge while burning.
	const float Flicker = 0.85f + 0.15f * FMath::Sin(float(Now) * 31.f);
	switch (Tier)
	{
	case EApexNitroTier::Normal:    AddEdgeGlow(Sy(150), WithA(ApexUI::Orange, 0.10f * Flicker)); break;
	case EApexNitroTier::Perfect:   AddEdgeGlow(Sy(170), WithA(ApexUI::NitroBlue, 0.16f * Flicker)); break;
	case EApexNitroTier::Shockwave: AddEdgeGlow(Sy(200), WithA(ApexUI::Magenta, 0.22f * Flicker)); break;
	default: break;
	}

	const float TT = float(Now - TakedownFlashTime);
	if (TT >= 0.f && TT < 0.45f)
	{
		AddEdgeGlow(Sy(190), WithA(ApexUI::Magenta, 0.4f * (1.f - TT / 0.45f)));
	}
	const float PT = float(Now - PerfectFlashTime);
	if (PT >= 0.f && PT < 0.4f)
	{
		AddEdgeGlow(Sy(220), WithA(ApexUI::NitroBlue, 0.35f * (1.f - PT / 0.4f)));
	}

	// Shockwave: white-out punch, expanding ring, magenta blaze.
	const float ST = float(Now - ShockTime);
	if (ST >= 0.f && ST < 0.9f)
	{
		if (ST < 0.3f)
		{
			const float K = 1.f - ST / 0.3f;
			AddRect(0.f, 0.f, W, H, WithA(FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Magenta, ST / 0.3f), 0.55f * K * K));
		}
		AddEdgeGlow(Sy(260), WithA(ApexUI::Magenta, 0.5f * (1.f - ST / 0.9f)));
		FlushTris();
		const float E = ApexUI::EaseOutCubic(ST / 0.9f);
		const float R = E * W * 0.8f;
		const float Thick = Sy(70) * (1.f - E) + Sy(4);
		const float Fade = 1.f - ST / 0.9f;
		AddArc(FVector2D(W * 0.5f, H * 0.5f), FMath::Max(0.f, R - Thick), R, 0.f, 360.f, 72, Premul(ApexUI::Magenta, 0.8f * Fade), Premul(ApexUI::Cyan, 0.8f * Fade));
		FlushTris(SE_BLEND_Additive);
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
		PreRaceSub = FText::Format(LOCTEXT("PreRaceSub", "{0} LAPS  ·  {1} RACERS  ·  GET READY"), FText::AsNumber(Laps), FText::AsNumber(Racers));
		MapColor = Info.ThemeColor;
	}

	const float Bar = Sy(118) * Amt;
	AddRect(0.f, 0.f, W, Bar, FLinearColor(0.f, 0.f, 0.01f, 0.92f));
	AddRect(0.f, H - Bar, W, Bar, FLinearColor(0.f, 0.f, 0.01f, 0.92f));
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
		const FVector2D BadgeC(Sx(158), Sy(90));
		if (bRecent)
		{
			// Coloured burst behind the badge: green for a gained place, red for a lost one.
			const FLinearColor Burst = bPositionImproved ? ApexUI::Success : ApexUI::Danger;
			const float K = 1.f - Saturate(PT / 0.6f);
			AddArc(BadgeC + FVector2D(Sx(6), 0.f), Sx(60) + PT * Sx(160), Sx(64) + PT * Sx(170), 0.f, 360.f, 48, Premul(Burst, 0.7f * K), Premul(Burst, 0.7f * K));
			FlushTris(SE_BLEND_Additive);
		}
		if (Pos <= 8 && HasTex(TexPos1 + Pos - 1))
		{
			DrawTexCentered(TexPos1 + Pos - 1, BadgeC, Punch, FLinearColor::White);
		}
		else
		{
			DrawTexCentered(TexPosBlank, BadgeC, Punch, FLinearColor::White);
			FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), Pos);
			DrawAscii(Buf, FontPosition, float(BadgeC.X) - Sx(30), float(BadgeC.Y) - Sy(4), FLinearColor::White, 0.5f, 0.5f, Punch);
		}
		if (bRecent)
		{
			// Brief white-hot flash on the badge itself.
			const float Flash = FMath::Exp(-PT * 9.f);
			DrawTexCentered(Pos <= 8 ? TexPos1 + Pos - 1 : TexPosBlank, BadgeC, Punch, FLinearColor(1.f, 1.f, 1.f, 0.6f * Flash));
		}
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("/%d"), NumRacers);
		DrawAscii(Buf, FontMedium, Sx(282), Sy(126), ApexUI::TextDim, 0.f, 0.5f);

		// Lap frame (baked LAP label); value cell holds "2/3". Final lap glows magenta.
		const FVector2D LapC(Sx(190), Sy(192));
		DrawTexCentered(TexLapFrame, LapC, 1.f, FLinearColor::White);
		const bool bFinalLap = Laps > 1 && LapNow == Laps;
		const FLinearColor LapCol = bFinalLap ? FLinearColor::LerpUsingHSV(ApexUI::HudMagenta, FLinearColor::White, ApexUI::Pulse(Now, 1.5f, 0.f, 0.4f)) : FLinearColor::White;
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), LapNow);
		const float ValueX = Sx(176);
		const float ValueY = Sy(194);
		const float NumW = DrawAscii(Buf, FontTime, ValueX, ValueY, LapCol, 0.f, 0.5f);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("/%d"), Laps);
		DrawAscii(Buf, FontMedium, ValueX + NumW + Sx(4), ValueY + Sy(5), ApexUI::TextDim, 0.f, 0.5f);
		if (bFinalLap)
		{
			DrawTextAt(Str.FinalLap, FontSmall, Sx(48), Sy(244), WithA(ApexUI::HudMagenta, ApexUI::Pulse(Now, 1.5f, 0.6f, 1.f)), 0.f, 0.5f);
		}
		return;
	}

	const float X0 = Sx(40);
	const float Y0 = Sy(34);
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
	const float RX = W - Sx(26);
	const float PW = Sx(330);
	const float LX = RX - PW;
	const float Y0 = Sy(30);
	const float PH = Sy(104);
	const float Skew = Sx(18);
	const FLinearColor Deep = WithA(ApexUI::HudNight, 0.82f);
	const FLinearColor Clear = WithA(ApexUI::HudNight, 0.f);
	AddQuadGradient(FVector2D(LX + Skew, Y0), FVector2D(RX + Skew * 0.f, Y0), FVector2D(RX, Y0 + PH), FVector2D(LX, Y0 + PH), Clear, Deep, Deep, Clear);
	AddQuadGradient(FVector2D(LX + Sx(60) + Skew, Y0), FVector2D(RX, Y0), FVector2D(RX, Y0 + Sy(2)), FVector2D(LX + Sx(60) + Skew, Y0 + Sy(2)),
		WithA(ApexUI::HudCyan, 0.f), ApexUI::HudCyan, ApexUI::HudCyan, WithA(ApexUI::HudCyan, 0.f));
	AddQuadGradient(FVector2D(LX + Sx(100), Y0 + PH - Sy(2)), FVector2D(RX, Y0 + PH - Sy(2)), FVector2D(RX, Y0 + PH), FVector2D(LX + Sx(100), Y0 + PH),
		WithA(ApexUI::HudCyan, 0.f), WithA(ApexUI::HudCyan, 0.6f), WithA(ApexUI::HudCyan, 0.6f), WithA(ApexUI::HudCyan, 0.f));
	AddRect(RX - Sx(4), Y0, Sx(4), PH, ApexUI::HudCyan);
	AddRect(RX - Sx(120), Y0 + PH + Sy(4), Sx(116), Sy(3), ApexUI::HudMagenta);
	FlushTris();

	TCHAR Buf[32];
	const float ValueX = RX - Sx(20);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), RaceTime);
	const float TimeW = DrawAscii(Buf, FontTime, ValueX, Y0 + Sy(36), FLinearColor::White, 1.f, 0.5f);
	DrawTextAt(Str.Time, FontTiny, ValueX - TimeW - Sx(14), Y0 + Sy(40), ApexUI::HudCyan, 1.f, 0.5f, 1.f, false);

	float LapTime = 0.f;
	float Best = 0.f;
	if (Me)
	{
		LapTime = Me->bFinished ? 0.f : FMath::Max(0.f, RaceTime - Me->CurrentLapStart);
		Best = Me->BestLap;
	}
	const float RowY = Y0 + Sy(80);
	DrawTextAt(Str.LapTime, FontTiny, LX + Sx(52), RowY, ApexUI::TextDim, 0.f, 0.5f, 1.f, false);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), LapTime);
	DrawAscii(Buf, FontSmall, LX + Sx(84), RowY, FLinearColor::White, 0.f, 0.5f);
	DrawTextAt(Str.Best, FontTiny, LX + Sx(184), RowY, ApexUI::TextDim, 0.f, 0.5f, 1.f, false);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), Best);
	DrawAscii(Buf, FontSmall, ValueX, RowY, Best > 0.f ? ApexUI::HudAmber : ApexUI::TextFaint, 1.f, 0.5f);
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
	const float X0 = W * 0.5f - BarW * 0.5f;
	const float Y = Sy(46);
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
			if (St.bIsPlayer || !Other)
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

void AApexHUD::DrawMinimap(AApexVehicle* V)
{
	// Kit: frame + mask share one 576 px canvas, mask disc r = 218 px (@2x) -> 109 at 1080p.
	const bool bKitMap = HasTex(TexMapFrame);
	const FVector2D C = bKitMap ? FVector2D(Sx(172), H - Sy(172)) : FVector2D(Sx(190), H - Sy(190));
	const float R = bKitMap ? Sx(109) : Sx(150);
	if (!bKitMap)
	{
		AddDisc(C, R + Sx(3), 56, WithA(ApexUI::Cyan, 0.45f));
	}
	AddDisc(C, R, 56, FLinearColor(0.004f, 0.008f, 0.03f, 0.78f));
	// Faint range rings + crosshair for depth.
	AddArc(C, R * 0.5f - Sx(0.75f), R * 0.5f + Sx(0.75f), 0.f, 360.f, 40, WithA(ApexUI::HudCyan, 0.12f), WithA(ApexUI::HudCyan, 0.12f));
	AddRect(float(C.X) - Sx(0.75f), float(C.Y) - R, Sx(1.5f), R * 2.f, WithA(ApexUI::HudCyan, 0.06f));
	AddRect(float(C.X) - R, float(C.Y) - Sx(0.75f), R * 2.f, Sx(1.5f), WithA(ApexUI::HudCyan, 0.06f));
	FlushTris();
	if (!bMapBuilt || MapPoints.Num() < 3)
	{
		DrawTexCentered(TexMapFrame, C, 1.f, FLinearColor::White);
		return;
	}

	// Zoom out with speed so you can see what is coming.
	const float SpeedFrac = Saturate(V->GetSpeedKmh() / FMath::Max(V->GetTopSpeedKmh(), 100.f));
	MapZoom = FMath::FInterpTo(MapZoom, FMath::Lerp(42000.f, 78000.f, SpeedFrac) * (bKitMap ? 0.8f : 1.f), Dt, 1.5f);
	const float K = R / MapZoom;

	const FVector Loc = V->GetActorLocation();
	const float Yaw = FMath::DegreesToRadians(float(V->GetActorRotation().Yaw));
	const FVector2D Fwd(FMath::Cos(Yaw), FMath::Sin(Yaw));
	const FVector2D Right(-Fwd.Y, Fwd.X);
	const FVector2D Origin(Loc.X, Loc.Y);
	const int32 N = MapPoints.Num();
	if (MapScratch.Num() != N)
	{
		MapScratch.SetNumUninitialized(N);
	}
	// Player-up rotation: world right -> screen right, world forward -> screen up.
	for (int32 i = 0; i < N; ++i)
	{
		const FVector2D D = MapPoints[i] - Origin;
		MapScratch[i] = FVector2D(FVector2D::DotProduct(D, Right) * K, -FVector2D::DotProduct(D, Fwd) * K);
	}

	const double ClipR = R * 0.94;
	const FLinearColor Edge(0.f, 0.005f, 0.02f, 0.95f);
	const FLinearColor Road = WithA(FLinearColor::LerpUsingHSV(MapColor, FLinearColor::White, 0.2f), 0.95f);
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const float Thick = Pass == 0 ? Sx(10) : Sx(5.f);
		const FLinearColor& Col = Pass == 0 ? Edge : Road;
		for (int32 i = 0; i < N; ++i)
		{
			FVector2D PA = MapScratch[i];
			FVector2D PB = MapScratch[(i + 1) % N];
			if (ClipToCircle(PA, PB, ClipR))
			{
				AddLine(C + PA, C + PB, Thick, Col);
			}
		}
		FlushTris();
	}

	// Start / finish marker.
	if (MapScratch[0].SizeSquared() < ClipR * ClipR)
	{
		const FVector2D P = C + MapScratch[0];
		AddRect(float(P.X) - Sx(5), float(P.Y) - Sx(5), Sx(10), Sx(10), FLinearColor(0.f, 0.f, 0.f, 0.9f));
		AddRect(float(P.X) - Sx(3.5f), float(P.Y) - Sx(3.5f), Sx(7), Sx(7), FLinearColor::White);
	}

	FlushTris();

	// Rivals: kit blips (the car one place ahead is the amber target); pinned to the rim when out of range.
	if (const AApexRaceGameState* GS = GetRaceState())
	{
		const FApexRacerStanding* MeSt = GS->GetPlayerStanding();
		const int32 TargetPos = MeSt ? MeSt->Position - 1 : 0;
		const bool bKitBlips = HasTex(TexMapRival);
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			for (const FApexRacerStanding& St : GS->Standings)
			{
				const AApexVehicle* Other = St.Vehicle.Get();
				if (!Other || St.bIsPlayer || Other == V)
				{
					continue;
				}
				const bool bTarget = TargetPos >= 1 && St.Position == TargetPos;
				if (bTarget != (Pass == 1))
				{
					continue;  // target last, on top
				}
				const FVector OL = Other->GetActorLocation();
				const FVector2D D = FVector2D(OL.X, OL.Y) - Origin;
				FVector2D P(FVector2D::DotProduct(D, Right) * K, -FVector2D::DotProduct(D, Fwd) * K);
				const double Len = P.Size();
				const bool bEdge = Len > ClipR * 0.93;
				if (bEdge)
				{
					P = P / Len * (ClipR * 0.93);
				}
				const float Alpha = bEdge ? 0.65f : 1.f;
				const FVector2D Q = C + P;
				if (bKitBlips)
				{
					const int32 Tex = (bTarget && HasTex(TexMapTarget)) ? TexMapTarget : TexMapRival;
					const float BlipScale = (bTarget ? 0.78f : 0.62f) * (bEdge ? 0.8f : 1.f);
					DrawTexCentered(Tex, Q, BlipScale, WithA(FLinearColor::White, Alpha));
				}
				else
				{
					const float Sz = bEdge ? Sx(4.5f) : Sx(6.5f);
					const FLinearColor Col = WithA(FLinearColor::LerpUsingHSV(Other->GetPaint(), FLinearColor::White, 0.25f), Alpha);
					const float O = Sz + Sx(1.5f);
					AddQuad(Q + FVector2D(0, -O), Q + FVector2D(O, 0), Q + FVector2D(0, O), Q + FVector2D(-O, 0), FLinearColor(0.f, 0.f, 0.f, 0.85f * Alpha));
					AddQuad(Q + FVector2D(0, -Sz), Q + FVector2D(Sz, 0), Q + FVector2D(0, Sz), Q + FVector2D(-Sz, 0), Col);
				}
			}
		}
		FlushTris();
	}

	DrawTexCentered(TexMapFrame, C, 1.f, FLinearColor::White);

	// Player arrow (always points up: the map turns around the car).
	if (HasTex(TexMapPlayer))
	{
		DrawTexCentered(TexMapPlayer, C, 0.5f, FLinearColor::White);
		return;
	}
	const FVector2D Tip = C + FVector2D(0, -Sx(13));
	const FVector2D L = C + FVector2D(-Sx(8.5f), Sx(9));
	const FVector2D Rr = C + FVector2D(Sx(8.5f), Sx(9));
	const FVector2D Notch = C + FVector2D(0, Sx(4));
	const FLinearColor Outline(0.f, 0.f, 0.f, 0.9f);
	const float OS = 1.4f;
	AddTri(C + (Tip - C) * OS, C + (Rr - C) * OS, C + (Notch - C) * OS, Outline, Outline, Outline);
	AddTri(C + (Tip - C) * OS, C + (Notch - C) * OS, C + (L - C) * OS, Outline, Outline, Outline);
	AddTri(Tip, Rr, Notch, FLinearColor::White, FLinearColor::White, FLinearColor::White);
	AddTri(Tip, Notch, L, FLinearColor::White, FLinearColor::White, FLinearColor::White);
	FlushTris();
}

void AApexHUD::DrawSpeedo(AApexVehicle* V)
{
	const float Speed = FMath::Max(0.f, V->GetSpeedKmh());
	DisplaySpeed = FMath::FInterpTo(DisplaySpeed, Speed, Dt, 14.f);
	if (HasTex(TexSpeedoRing) && HasTex(TexSpeedoTicksOn) && HasTex(TexSpeedoNeedle) && HasTex(TexSpeedoHub))
	{
		// Kit dial: 270 deg sweep from -135 (bottom-left) clockwise; the ring art has 8 major divisions.
		const float DialScale = 0.9f;
		const FVector2D DC(W - Sx(208), H - Sy(206));
		const float TopKmh = FMath::Max(V->GetTopSpeedKmh(), 100.f);
		const float Dial = FMath::Max(200.f, FMath::CeilToFloat(TopKmh * 1.05f / 40.f) * 40.f);
		const float Norm = Saturate(DisplaySpeed / Dial);
		const EApexNitroTier SpTier = V->GetNitroTier();
		const float DialPx = float(TexSize(TexSpeedoRing, DialScale).X);  // full canvas (832 @2x)
		const float PxPerKit = DialPx / 832.f;

		// Tier halo behind the dial while burning.
		if (SpTier != EApexNitroTier::Off)
		{
			const FLinearColor Halo = SpTier == EApexNitroTier::Shockwave ? ApexUI::HudMagenta : (SpTier == EApexNitroTier::Perfect ? ApexUI::HudCyan : ApexUI::HudNitro);
			const float Fl = 0.8f + 0.2f * FMath::Sin(float(Now) * 30.f);
			AddArc(DC, 380.f * PxPerKit, 430.f * PxPerKit, 0.f, 360.f, 64, Premul(Halo, 0.35f * Fl), Premul(Halo, 0.35f * Fl));
			FlushTris(SE_BLEND_Additive);
		}
		DrawTexCentered(TexSpeedoRing, DC, DialScale, FLinearColor::White);
		DrawTexCentered(TexSpeedoTicksOff, DC, DialScale, FLinearColor::White);
		// Lit segments: whole cells only (54 cells of 5 deg); each cell's glow ends at its boundary, so the wedge cut is clean.
		const int32 Lit = FMath::Clamp(FMath::FloorToInt(Norm * 54.f + 0.001f), 0, 54);
		if (Lit > 0)
		{
			DrawTexWedge(TexSpeedoTicksOn, DC, DialScale, -135.f, -135.f + 5.f * float(Lit), FLinearColor::White);
		}

		// Labels every other major division (0, 1/4 .. full scale) between the hub and the ticks.
		TCHAR LBuf[16];
		for (int32 k = 0; k <= 8; k += 2)
		{
			const float Deg = -135.f + 33.75f * float(k);
			const float Rad = FMath::DegreesToRadians(Deg);
			const FVector2D P = DC + FVector2D(FMath::Sin(Rad), -FMath::Cos(Rad)) * (250.f * PxPerKit);
			const float Kmh = Dial * float(k) / 8.f;
			FCString::Snprintf(LBuf, UE_ARRAY_COUNT(LBuf), TEXT("%d"), FMath::RoundToInt(Kmh));
			const bool bPast = Norm * 8.f >= float(k) - 0.01f && k > 0;
			DrawAscii(LBuf, FontTiny, float(P.X), float(P.Y), WithA(bPast ? FLinearColor::White : ApexUI::TextDim, bPast ? 0.95f : 0.7f), 0.5f, 0.5f, 1.f, false);
		}

		// Needle under the hub (only the outer blade shows), then the digital readout on the hub.
		DrawTexCentered(TexSpeedoNeedle, DC, DialScale, FLinearColor::White, -135.f + 270.f * Norm);
		DrawTexCentered(TexSpeedoHub, DC, DialScale, FLinearColor::White);

		const int32 ShownKmh = FMath::Clamp(FMath::RoundToInt(DisplaySpeed), 0, 999);
		TCHAR SBuf[8];
		FCString::Snprintf(SBuf, UE_ARRAY_COUNT(SBuf), TEXT("%d"), ShownKmh);
		const int32 SLen = FCString::Strlen(SBuf);
		const float DW = Fonts[FontSpeed].DigitAdvance;
		const float SX = float(DC.X) - DW * 1.5f;
		const float SY = float(DC.Y) - Sy(10);
		FLinearColor SpeedTint = FLinearColor::White;
		switch (SpTier)
		{
		case EApexNitroTier::Normal:    SpeedTint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::HudNitro, 0.35f); break;
		case EApexNitroTier::Perfect:   SpeedTint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::HudCyan, 0.45f); break;
		case EApexNitroTier::Shockwave: SpeedTint = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::HudMagenta, 0.45f); break;
		default: break;
		}
		for (int32 i = 0; i < 3 - SLen; ++i)
		{
			DrawAscii(TEXT("0"), FontSpeed, SX + DW * float(i), SY, WithA(FLinearColor::White, 0.1f), 0.f, 0.5f, 1.f, false);
		}
		DrawAscii(SBuf, FontSpeed, SX + DW * float(3 - SLen), SY, SpeedTint, 0.f, 0.5f);
		DrawTextAt(Str.Kmh, FontTiny, float(DC.X), float(DC.Y) + Sy(36), ApexUI::HudCyan, 0.5f, 0.5f, 1.f, false);
		return;
	}

	const FVector2D C(W - Sx(235), H - Sy(230));
	const float R = Sx(150);
	const float Th = Sx(15);
	const float Top = FMath::Max(V->GetTopSpeedKmh(), 100.f);
	const float DialMax = FMath::CeilToFloat(Top * 1.25f / 50.f) * 50.f;
	const float StartDeg = 135.f;
	const float Sweep = 270.f;
	const float Frac = Saturate(DisplaySpeed / DialMax);
	const float TopFrac = Saturate(Top / DialMax);
	const EApexNitroTier Tier = V->GetNitroTier();

	AddDisc(C, R - Th * 0.5f - Sx(6), 56, FLinearColor(0.004f, 0.008f, 0.03f, 0.66f));
	AddArc(C, R - Th * 0.5f, R + Th * 0.5f, StartDeg, StartDeg + Sweep * TopFrac, 54, WithA(ApexUI::PanelNavyLight, 0.9f), WithA(ApexUI::PanelNavyLight, 0.9f));
	AddArc(C, R - Th * 0.5f, R + Th * 0.5f, StartDeg + Sweep * TopFrac, StartDeg + Sweep, 14, WithA(ApexUI::Magenta, 0.22f), WithA(ApexUI::Magenta, 0.4f));

	FLinearColor ColA = ApexUI::Cyan;
	FLinearColor ColB = FLinearColor::LerpUsingHSV(ApexUI::Cyan, ApexUI::Magenta, Frac);
	if (Tier == EApexNitroTier::Normal) { ColA = ApexUI::Orange; ColB = ApexUI::Gold; }
	else if (Tier == EApexNitroTier::Perfect) { ColA = ApexUI::NitroBlue; ColB = FLinearColor::White; }
	else if (Tier == EApexNitroTier::Shockwave) { ColA = ApexUI::Magenta; ColB = FLinearColor::White; }
	if (Frac > 0.002f)
	{
		AddArc(C, R - Th * 0.5f, R + Th * 0.5f, StartDeg, StartDeg + Sweep * Frac, FMath::Max(2, FMath::RoundToInt(64.f * Frac)), ColA, ColB);
	}

	// Ticks every 20 km/h, majors every 100.
	for (float Kmh = 0.f; Kmh <= DialMax + 0.5f; Kmh += 20.f)
	{
		const bool bMajor = FMath::IsNearlyZero(FMath::Fmod(Kmh, 100.f));
		const float Ang = FMath::DegreesToRadians(StartDeg + Sweep * Kmh / DialMax);
		const FVector2D Dir(FMath::Cos(Ang), FMath::Sin(Ang));
		const float R0 = R - Th * 0.5f - Sx(bMajor ? 14.f : 7.f);
		const float R1 = R - Th * 0.5f - Sx(3.f);
		AddLine(C + Dir * R0, C + Dir * R1, Sx(bMajor ? 3.f : 1.5f), WithA(FLinearColor::White, bMajor ? 0.85f : 0.4f));
	}
	AddArc(C, R + Th * 0.5f + Sx(3), R + Th * 0.5f + Sx(4.5f), StartDeg, StartDeg + Sweep, 60, WithA(ApexUI::Cyan, 0.35f), WithA(ApexUI::Cyan, 0.35f));
	FlushTris();

	// Hot needle head.
	{
		const float Ang = FMath::DegreesToRadians(StartDeg + Sweep * Frac);
		const FVector2D Head = C + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * R;
		AddDisc(Head, Sx(16), 18, Premul(ColB, 0.55f));
		AddDisc(Head, Sx(6), 12, Premul(FLinearColor::White, 0.95f));
		FlushTris(SE_BLEND_Additive);
	}

	// Major tick labels (hundreds).
	TCHAR Buf[16];
	for (float Kmh = 0.f; Kmh <= DialMax + 0.5f; Kmh += 100.f)
	{
		const float Ang = FMath::DegreesToRadians(StartDeg + Sweep * Kmh / DialMax);
		const FVector2D P = C + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * (R - Th * 0.5f - Sx(30));
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), FMath::RoundToInt(Kmh));
		DrawAscii(Buf, FontTiny, float(P.X), float(P.Y), WithA(FLinearColor::White, Kmh > Top ? 0.5f : 0.75f), 0.5f, 0.5f, 1.f, false);
	}

	// Digital readout with dim leading zeros (fixed 3-digit cell, never jitters).
	const int32 Shown = FMath::Clamp(FMath::RoundToInt(DisplaySpeed), 0, 999);
	FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), Shown);
	const int32 Len = FCString::Strlen(Buf);
	const float DigitW = Fonts[FontSpeed].DigitAdvance;
	const float StartX = float(C.X) - DigitW * 1.5f;
	const float DigitY = float(C.Y) - Sy(8);
	const FLinearColor SpeedCol = (Tier == EApexNitroTier::Off) ? FLinearColor::White : FLinearColor::LerpUsingHSV(FLinearColor::White, ColA, 0.35f);
	for (int32 i = 0; i < 3 - Len; ++i)
	{
		DrawAscii(TEXT("0"), FontSpeed, StartX + DigitW * float(i), DigitY, WithA(FLinearColor::White, 0.12f), 0.f, 0.5f, 1.f, false);
	}
	DrawAscii(Buf, FontSpeed, StartX + DigitW * float(3 - Len), DigitY, SpeedCol, 0.f, 0.5f);
	DrawTextAt(Str.Kmh, FontTiny, float(C.X), float(C.Y) + Sy(38), ApexUI::Cyan, 0.5f, 0.5f, 1.f, false);
}

void AApexHUD::DrawNitro(AApexVehicle* V)
{
	const float Nitro = Saturate(V->GetNitroAmount());
	const EApexNitroTier Tier = V->GetNitroTier();
	const bool bWindow = V->IsPerfectWindowOpen();
	DisplayNitro = FMath::FInterpTo(DisplayNitro, Nitro, Dt, 10.f);

	const int32 Level = FMath::Clamp(FMath::FloorToInt(Nitro * 3.f + 0.001f), 0, 3);
	if (Level > LastNitroLevel)
	{
		NitroLevelTime = Now;
	}
	LastNitroLevel = Level;

	if (HasTex(TexNitroFrame) && HasTex(TexNitroFill1) && HasTex(TexNitroFill2) && HasTex(TexNitroFill3))
	{
		// Kit bar, bottom centre. All layers share one 1152x288 (@2x) canvas; fill area x 104..1048, y 114..178.
		// apex.HUD.Demo: perfect window -> boost -> perfect -> full bar -> shockwave (display only).
		const float NDemoT = float(Now - DemoNitroStart);
		const int32 NDemo = (NDemoT >= 0.f && NDemoT < 6.f) ? FMath::FloorToInt(NDemoT / 1.2f) : -1;
		EApexNitroTier NTier = V->GetNitroTier();
		bool bPerfectWin = V->IsPerfectWindowOpen();
		bool bFullBar = Nitro >= 0.999f;
		if (NDemo >= 0)
		{
			static const EApexNitroTier DemoTiers[5] = { EApexNitroTier::Off, EApexNitroTier::Normal, EApexNitroTier::Perfect, EApexNitroTier::Off, EApexNitroTier::Shockwave };
			NTier = DemoTiers[FMath::Min(NDemo, 4)];
			bPerfectWin = NDemo == 0;
			bFullBar = NDemo == 3;
			DisplayNitro = NDemo == 3 ? 1.f : (NDemo == 4 ? 1.f - (NDemoT - 4.8f) / 1.2f * 0.5f : DisplayNitro);
			if (NDemo == 4 && Now - ShockTime > 1.5)
			{
				ShockTime = Now;
			}
		}
		const bool bBurn = NTier != EApexNitroTier::Off;
		const float Tm = float(Now);
		const FVector2D BarC(W * 0.5f, H - Sy(58));
		const FVector2D Canvas2 = TexSize(TexNitroFrame);
		const float CX0 = float(BarC.X - Canvas2.X * 0.5);
		const float CY0 = float(BarC.Y - Canvas2.Y * 0.5);
		const float Px = float(Canvas2.X) / 1152.f;  // screen px per kit px

		int32 FillTier = 0;  // 0 = T1 nitro blue, 1 = T2 cyan (perfect), 2 = T3 magenta (shockwave / full bar)
		if (NTier == EApexNitroTier::Perfect) { FillTier = 1; }
		else if (NTier == EApexNitroTier::Shockwave || (!bBurn && bFullBar)) { FillTier = 2; }
		const FLinearColor TierCol = FillTier == 2 ? ApexUI::HudMagenta : (FillTier == 1 ? ApexUI::HudCyan : ApexUI::HudNitro);

		// Glow: steady while burning, breathing when the bar is full, strobing in the perfect window.
		float GlowA = 0.f;
		if (bPerfectWin) { GlowA = 0.55f + 0.45f * FMath::Sin(Tm * 28.f); }
		else if (bBurn) { GlowA = 0.85f + 0.15f * FMath::Sin(Tm * 31.f); }
		else if (bFullBar) { GlowA = ApexUI::Pulse(Now, 1.6f, 0.35f, 0.9f); }
		if (GlowA > 0.01f)
		{
			DrawTexCentered(bPerfectWin ? TexNitroGlow2 : TexNitroGlow1 + FillTier, BarC, 1.f, WithA(FLinearColor::White, GlowA));
		}
		DrawTexCentered(TexNitroFrame, BarC, 1.f, FLinearColor::White);
		const float FillU = (104.f + 944.f * DisplayNitro) / 1152.f;
		if (DisplayNitro > 0.002f)
		{
			const float Bright = bBurn ? 1.f + 0.25f * FMath::Sin(Tm * 40.f) : 1.f;
			DrawTexRect(TexNitroFill1 + FillTier, CX0, CY0, float(Canvas2.X) * FillU, float(Canvas2.Y), FVector2D(0.f, 0.f), FVector2D(FillU, 1.f),
				FLinearColor(Bright, Bright, Bright, 1.f));
		}

		// Moving sheen across the fill while burning (the stripes read as flowing).
		const float FX0 = CX0 + 104.f * Px;
		const float FY0 = CY0 + 114.f * Px;
		const float FW = 944.f * Px;
		const float FH = 64.f * Px;
		const float FillW = FW * DisplayNitro;
		const float FSkew = 26.f * Px;  // the fill parallelogram leans right
		if (bBurn && FillW > Sx(20))
		{
			const float Band = Sx(70);
			const float Pos = FMath::Frac(Tm * 1.8f) * (FillW + Band) - Band;
			const float A0 = FMath::Clamp(Pos, 0.f, FillW);
			const float A1 = FMath::Clamp(Pos + Band, 0.f, FillW);
			if (A1 > A0 + 1.f)
			{
				const float Mid = (A0 + A1) * 0.5f;
				const FLinearColor Hot = Premul(FLinearColor::White, 0.45f);
				const FLinearColor Off = Premul(FLinearColor::White, 0.f);
				AddQuadGradient(FVector2D(FX0 + A0 + FSkew, FY0), FVector2D(FX0 + Mid + FSkew, FY0), FVector2D(FX0 + Mid, FY0 + FH), FVector2D(FX0 + A0, FY0 + FH), Off, Hot, Hot, Off);
				AddQuadGradient(FVector2D(FX0 + Mid + FSkew, FY0), FVector2D(FX0 + A1 + FSkew, FY0), FVector2D(FX0 + A1, FY0 + FH), FVector2D(FX0 + Mid, FY0 + FH), Hot, Off, Off, Hot);
				FlushTris(SE_BLEND_Additive);
			}
		}
		// A third just charged: flash that cell.
		const float LT = float(Now - NitroLevelTime);
		if (LT >= 0.f && LT < 0.5f && Level > 0)
		{
			const float CellX = FX0 + FW * float(Level - 1) / 3.f;
			const float K = 1.f - LT / 0.5f;
			AddQuad(FVector2D(CellX + FSkew, FY0 - Sy(3)), FVector2D(CellX + FW / 3.f + FSkew, FY0 - Sy(3)), FVector2D(CellX + FW / 3.f, FY0 + FH + Sy(3)), FVector2D(CellX, FY0 + FH + Sy(3)),
				Premul(FLinearColor::White, 0.6f * K * K));
			FlushTris(SE_BLEND_Additive);
		}

		// Shockwave blaze: outlines racing outward from the bar.
		const float SWT = float(Now - ShockTime);
		if (SWT >= 0.f && SWT < 1.1f)
		{
			const float BX0 = CX0 + 94.f * Px;
			const float BX1 = CX0 + 1058.f * Px;
			const float BY0 = CY0 + 96.f * Px;
			const float BY1 = CY0 + 196.f * Px;
			for (int32 k = 0; k < 3; ++k)
			{
				const float RT = SWT - 0.12f * float(k);
				if (RT < 0.f || RT > 0.7f)
				{
					continue;
				}
				const float E = ApexUI::EaseOutCubic(RT / 0.7f);
				const float G = Sx(4) + E * Sx(46);
				const FLinearColor OL = Premul(FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::HudMagenta, E), (1.f - RT / 0.7f) * 0.7f);
				const float LW = Sx(3);
				const FVector2D P0(BX0 - G + FSkew, BY0 - G), P1(BX1 + G + FSkew, BY0 - G), P2(BX1 + G, BY1 + G), P3(BX0 - G, BY1 + G);
				AddLine(P0, P1, LW, OL);
				AddLine(P1, P2, LW, OL);
				AddLine(P2, P3, LW, OL);
				AddLine(P3, P0, LW, OL);
			}
			FlushTris(SE_BLEND_Additive);
		}

		// Labels above the bar: NITRO + charge pips (one per third) on the left, the tier state on the right.
		const float LabelY = CY0 + 80.f * Px;
		const float LeftX = FX0 + FSkew;
		DrawTextAt(Str.Nitro, FontSmall, LeftX, LabelY, ApexUI::HudCyan, 0.f, 0.5f, 1.f, true);
		const float PipX = LeftX + float(MeasureText(Str.Nitro, FontSmall).X) + Sx(12);
		const int32 PipLevel = NDemo >= 3 ? 3 : Level;
		for (int32 i = 0; i < 3; ++i)
		{
			const bool bOn = i < PipLevel;
			const FLinearColor PC = bOn ? (PipLevel == 3 ? ApexUI::HudMagenta : TierCol) : FLinearColor(0.1f, 0.14f, 0.26f, 0.9f);
			AddSkewRect(PipX + float(i) * Sx(22), LabelY - Sy(7), Sx(16), Sy(14), Sx(5), PC);
		}
		FlushTris();
		TCHAR NBuf[8];
		FCString::Snprintf(NBuf, UE_ARRAY_COUNT(NBuf), TEXT("x%d"), PipLevel);
		DrawAscii(NBuf, FontSmall, PipX + Sx(72), LabelY, PipLevel > 0 ? FLinearColor::White : ApexUI::TextFaint, 0.f, 0.5f);

		const FText* StateText = nullptr;
		FLinearColor StateCol = FLinearColor::White;
		float StateScale = 1.f;
		if (bPerfectWin)
		{
			StateText = &Str.Tap;
			StateCol = FLinearColor::LerpUsingHSV(ApexUI::HudCyan, FLinearColor::White, 0.5f + 0.5f * FMath::Sin(Tm * 28.f));
			StateScale = 1.2f + 0.08f * FMath::Sin(Tm * 28.f);
		}
		else if (NTier == EApexNitroTier::Shockwave) { StateText = &Str.Shockwave; StateCol = ApexUI::HudMagenta; StateScale = 1.1f; }
		else if (NTier == EApexNitroTier::Perfect)   { StateText = &Str.Perfect; StateCol = ApexUI::HudCyan; StateScale = 1.05f; }
		else if (NTier == EApexNitroTier::Normal)    { StateText = &Str.Burning; StateCol = ApexUI::HudNitro; }
		else if (bFullBar)
		{
			StateText = &Str.ShockReady;
			StateCol = FLinearColor::LerpUsingHSV(ApexUI::HudMagenta, FLinearColor::White, ApexUI::Pulse(Now, 2.f, 0.f, 0.5f));
		}
		if (StateText)
		{
			DrawTextAt(*StateText, FontSmall, FX0 + FW + FSkew, LabelY, StateCol, 1.f, 0.5f, StateScale);
		}
		return;
	}

	const float TotalW = Sx(560);
	const float X0 = W - Sx(40) - TotalW;
	const float Y0 = H - Sy(62);
	const float BH = Sy(22);
	const float Skew = Sx(10);
	const float Gap = Sx(8);
	const float SegW = (TotalW - 3.f * Gap) / 4.f;
	const bool bFull = Nitro >= 0.999f;
	const float T = float(Now);

	FLinearColor FillCol = ApexUI::Cyan;
	switch (Tier)
	{
	case EApexNitroTier::Normal:
		FillCol = FLinearColor::LerpUsingHSV(ApexUI::Orange, ApexUI::Gold, 0.5f + 0.5f * FMath::Sin(T * 40.f));
		break;
	case EApexNitroTier::Perfect:
		FillCol = FLinearColor::LerpUsingHSV(ApexUI::NitroBlue, FLinearColor::White, 0.3f + 0.3f * FMath::Sin(T * 50.f));
		break;
	case EApexNitroTier::Shockwave:
		FillCol = FLinearColor::LerpUsingHSV(ApexUI::Magenta, FLinearColor::White, 0.5f + 0.5f * FMath::Sin(T * 60.f));
		break;
	default:
		if (bFull)
		{
			FillCol = FLinearColor::LerpUsingHSV(ApexUI::Cyan, ApexUI::Magenta, ApexUI::Pulse(Now, 1.6f));
		}
		break;
	}

	// Additive halo behind the bar while burning / full.
	const bool bBurning = Tier != EApexNitroTier::Off;
	if (bBurning || bFull)
	{
		const float Glow = bBurning ? 0.4f : ApexUI::Pulse(Now, 1.6f, 0.15f, 0.35f);
		const float G = Sx(10);
		AddSkewRect(X0 - G, Y0 - G, TotalW + 2.f * G, BH + 2.f * G, Skew, Premul(FillCol, Glow * 0.5f));
		FlushTris(SE_BLEND_Additive);
	}

	for (int32 i = 0; i < 4; ++i)
	{
		const float X = X0 + float(i) * (SegW + Gap);
		AddSkewRect(X, Y0, SegW, BH, Skew, FLinearColor(0.01f, 0.02f, 0.06f, 0.82f));
		const float F = Saturate(DisplayNitro * 4.f - float(i));
		if (F > 0.f)
		{
			const FLinearColor C = (F >= 1.f || bBurning) ? FillCol : WithA(FillCol, 0.65f);
			// Partial fill of a parallelogram keeps the lean.
			AddQuad(FVector2D(X + Skew, Y0), FVector2D(X + Skew + SegW * F, Y0), FVector2D(X + SegW * F, Y0 + BH), FVector2D(X, Y0 + BH), C);
			// Glossy top strip.
			AddQuad(FVector2D(X + Skew, Y0), FVector2D(X + Skew + SegW * F, Y0), FVector2D(X + Skew * 0.7f + SegW * F, Y0 + BH * 0.3f), FVector2D(X + Skew * 0.7f, Y0 + BH * 0.3f),
				WithA(FLinearColor::White, 0.25f));
		}
		// Perfect window: segments strobe white so the re-tap is unmissable.
		if (bWindow)
		{
			const float Strobe = 0.5f + 0.5f * FMath::Sin(T * 28.f);
			const FLinearColor OL = WithA(FLinearColor::White, 0.35f + 0.6f * Strobe);
			const float LW = Sx(2.5f);
			AddLine(FVector2D(X + Skew, Y0), FVector2D(X + SegW + Skew, Y0), LW, OL);
			AddLine(FVector2D(X + SegW + Skew, Y0), FVector2D(X + SegW, Y0 + BH), LW, OL);
			AddLine(FVector2D(X + SegW, Y0 + BH), FVector2D(X, Y0 + BH), LW, OL);
			AddLine(FVector2D(X, Y0 + BH), FVector2D(X + Skew, Y0), LW, OL);
		}
	}
	FlushTris();

	// Shockwave blaze: rings racing outward from the bar.
	const float ST = float(Now - ShockTime);
	if (ST >= 0.f && ST < 1.1f)
	{
		for (int32 k = 0; k < 3; ++k)
		{
			const float LT = ST - 0.12f * float(k);
			if (LT < 0.f || LT > 0.7f)
			{
				continue;
			}
			const float E = ApexUI::EaseOutCubic(LT / 0.7f);
			const float G = Sx(6) + E * Sx(46);
			const float Fade = (1.f - LT / 0.7f) * 0.7f;
			const FLinearColor OL = Premul(FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Magenta, E), Fade);
			const float LW = Sx(3);
			const FVector2D P0(X0 - G + Skew, Y0 - G), P1(X0 + TotalW + G + Skew, Y0 - G), P2(X0 + TotalW + G, Y0 + BH + G), P3(X0 - G, Y0 + BH + G);
			AddLine(P0, P1, LW, OL);
			AddLine(P1, P2, LW, OL);
			AddLine(P2, P3, LW, OL);
			AddLine(P3, P0, LW, OL);
		}
		FlushTris(SE_BLEND_Additive);
	}

	// Labels.
	DrawTextAt(Str.Nitro, FontTiny, X0 + Skew, Y0 - Sy(16), ApexUI::Cyan, 0.f, 0.5f, 1.f, false);
	const FText* TierText = nullptr;
	FLinearColor TierCol = FLinearColor::White;
	float TierScale = 1.f;
	if (bWindow)
	{
		TierText = &Str.Tap;
		TierCol = WithA(FLinearColor::White, 0.6f + 0.4f * FMath::Sin(T * 28.f));
		TierScale = 1.15f;
	}
	else if (Tier == EApexNitroTier::Shockwave) { TierText = &Str.Shockwave; TierCol = ApexUI::Magenta; }
	else if (Tier == EApexNitroTier::Perfect)   { TierText = &Str.Perfect; TierCol = ApexUI::NitroBlue; }
	else if (Tier == EApexNitroTier::Normal)    { TierText = &Str.Burning; TierCol = ApexUI::Orange; }
	else if (bFull)
	{
		TierText = &Str.ShockReady;
		TierCol = FLinearColor::LerpUsingHSV(ApexUI::Magenta, FLinearColor::White, ApexUI::Pulse(Now, 2.f, 0.f, 0.5f));
	}
	if (TierText)
	{
		DrawTextAt(*TierText, FontSmall, X0 + TotalW + Skew, Y0 - Sy(16), TierCol, 1.f, 0.5f, TierScale);
	}
}

void AApexHUD::DrawDriftAndAir(AApexVehicle* V)
{
	TCHAR Buf[32];

	// Live drift chain meter above the nitro bar: score, chain multiplier chip, slip-angle bar.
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
		const float CY = H - Sy(166);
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

	// Hang-time counter, upper centre (under the progress strip).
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
		const float CY = Sy(150);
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

void AApexHUD::DrawPopups()
{
	// Age out (newest first; expired ones are always at the tail, but compact defensively).
	int32 Write = 0;
	for (int32 i = 0; i < NumPopups; ++i)
	{
		Popups[i].Age += Dt;
		if (Popups[i].Age < Popups[i].Life)
		{
			if (Write != i)
			{
				Popups[Write] = Popups[i];
			}
			++Write;
		}
	}
	NumPopups = Write;
	if (NumPopups == 0)
	{
		return;
	}

	// Upper-centre stack: the newest callout is big at the top, older ones shrink and slide down under it.
	// Slot targets top-down; drawn bottom-up so the newest lands on top. A live lap banner pushes the stack down;
	// the WRONG WAY panel (centred at 0.34 H, 104 high) pushes it below that panel.
	const bool bBannerLive = !BannerText.IsEmpty() && Now - BannerTime >= 0.0 && Now - BannerTime < BannerLife;
	float SlotY = bWrongWay ? 472.f : (bBannerLive ? 318.f : 262.f);
	float TargetY[MaxPopups];
	for (int32 i = 0; i < NumPopups; ++i)
	{
		TargetY[i] = SlotY;
		SlotY += (i == 0) ? 112.f : 74.f;
	}

	for (int32 i = NumPopups - 1; i >= 0; --i)
	{
		FApexHudPopup& P = Popups[i];
		P.Y = FMath::FInterpTo(P.Y, TargetY[i], Dt, 14.f);
		P.Punch = FMath::Max(0.f, P.Punch - Dt * 4.f);

		// Slam in: 1.6 -> 1.0 with an overshoot over 0.18 s, white-hot flash, then a 0.25 s fade + slide at the end.
		const float InT = Saturate(P.Age / 0.18f);
		const float Slam = FMath::Lerp(1.6f, 1.f, ApexUI::EaseOutBack(InT, 2.2f));
		const float SlotScale = (i == 0) ? 1.f : 0.66f;
		const float Scale = FMath::Max(0.05f, FMath::Min(P.Scale, 1.25f) * Slam * SlotScale * (1.f + 0.22f * P.Punch));
		const float FadeIn = Saturate(P.Age / 0.05f);
		const float FadeOut = Saturate((P.Life - P.Age) / 0.25f);
		const float Alpha = FadeIn * FadeOut * (i == 0 ? 1.f : 0.8f);
		const float Slide = (1.f - FadeOut) * Sy(40);
		const float Flash = FMath::Exp(-P.Age * 11.f) + 0.8f * P.Punch * P.Punch;
		const FVector2D C(W * 0.5f, Sy(P.Y) + Slide);

		// Speed streaks bursting sideways on arrival.
		if (P.Age < 0.45f && i == 0)
		{
			const float E = ApexUI::EaseOutCubic(P.Age / 0.45f);
			const float K = 1.f - P.Age / 0.45f;
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				for (int32 Ln = 0; Ln < 3; ++Ln)
				{
					const float LY = float(C.Y) + Sy(-22.f + 22.f * float(Ln));
					const float In = Sx(200) + E * Sx(260) + Sx(30) * float(Ln);
					const float Out = In + Sx(140) * K + Sx(20);
					const FVector2D A(float(C.X) + float(Side) * In, LY);
					const FVector2D B(float(C.X) + float(Side) * Out, LY);
					const FLinearColor Hot = Premul(FLinearColor::LerpUsingHSV(P.Color, FLinearColor::White, 0.4f), 0.85f * K * Alpha);
					const FLinearColor Cold = Premul(P.Color, 0.f);
					const float HT = Sy(3.5f - float(Ln));
					AddQuadGradient(A + FVector2D(0, -HT), B + FVector2D(0, -HT * 0.3f), B + FVector2D(0, HT * 0.3f), A + FVector2D(0, HT), Hot, Cold, Cold, Hot);
				}
			}
			FlushTris(SE_BLEND_Additive);
		}

		const float BannerScale = 0.86f * Scale;
		const bool bKitBanner = P.Banner >= 0 && HasTex(P.Banner);
		const bool bRibbon = !bKitBanner && HasTex(TexPopRibbon);
		float BannerHalfH = Sy(34) * Scale;
		const float TextScale = Scale * 0.95f;
		if (bKitBanner || bRibbon)
		{
			const int32 Tex = bKitBanner ? P.Banner : TexPopRibbon;
			const FVector2D Full = TexSize(Tex, BannerScale);
			BannerHalfH = float(Full.Y) * (151.f / 256.f) * 0.5f;
			// The blank ribbon stretches sideways so its dark core (about 62% of the art) always holds the word.
			float RW = float(Full.X);
			if (bRibbon)
			{
				RW = FMath::Max(RW, float(MeasureText(P.Text, FontBanner).X) * TextScale / 0.6f);
			}
			const float RX0 = float(C.X) - RW * 0.5f;
			const float RY0 = float(C.Y - Full.Y * 0.5);
			DrawTexRect(Tex, RX0, RY0, RW, float(Full.Y), FVector2D(0.f, 0.f), FVector2D(1.f, 1.f), WithA(FLinearColor::White, Alpha));
			if (Flash > 0.02f)
			{
				// Over-bright second pass: the Canvas clamps it to a white-hot flash that cools to the art.
				const float FK = FMath::Min(Flash, 1.f);
				DrawTexRect(Tex, RX0, RY0, RW, float(Full.Y), FVector2D(0.f, 0.f), FVector2D(1.f, 1.f),
					FLinearColor(1.f + 2.f * FK, 1.f + 2.f * FK, 1.f + 2.f * FK, 0.55f * FK * Alpha));
			}
		}
		else
		{
			const FVector2D TS = MeasureText(P.Text, FontBanner) * Scale;
			AddSkewRect(float(C.X - TS.X * 0.5) - Sx(30), float(C.Y) - BannerHalfH, float(TS.X) + Sx(60), BannerHalfH * 2.f, Sx(14), WithA(ApexUI::HudNight, 0.8f * Alpha));
			AddSkewRect(float(C.X - TS.X * 0.5) - Sx(30), float(C.Y) + BannerHalfH - Sy(3), float(TS.X) + Sx(60), Sy(3), Sx(1), WithA(P.Color, Alpha));
			FlushTris();
		}
		if (!bKitBanner)
		{
			// Ribbon / fallback: the word itself, with a coloured underline accent.
			const FLinearColor TextCol = WithA(FLinearColor::LerpUsingHSV(P.Color, FLinearColor::White, 0.45f), Alpha);
			DrawTextAt(P.Text, FontBanner, float(C.X), float(C.Y) - Sy(2) * Scale, TextCol, 0.5f, 0.5f, TextScale);
			if (bRibbon)
			{
				const FVector2D TS = MeasureText(P.Text, FontBanner) * TextScale;
				AddSkewRect(float(C.X - TS.X * 0.5), float(C.Y) + BannerHalfH * 0.62f, float(TS.X), Sy(3) * Scale, Sx(2), WithA(P.Color, Alpha));
				FlushTris();
			}
		}
		if (!P.Sub.IsEmpty())
		{
			const float SubT = Saturate((P.Age - 0.08f) / 0.16f);
			const float SubScale = Scale * (i == 0 ? 1.2f : 0.95f) * FMath::Lerp(1.5f, 1.f, ApexUI::EaseOutBack(SubT, 2.f));
			const FLinearColor SubCol = WithA(FLinearColor::LerpUsingHSV(ApexUI::HudAmber, FLinearColor::White, 0.55f), Alpha * SubT);
			DrawTextAt(P.Sub, FontPopup, float(C.X), float(C.Y) + BannerHalfH + Sy(20) * Scale, SubCol, 0.5f, 0.5f, SubScale);
		}
	}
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
	const float RX = W - Sx(26);
	for (int32 i = 0; i < NumMinor; ++i)
	{
		FApexHudPopup& P = Minor[i];
		P.Y = FMath::FInterpTo(P.Y, 186.f + 44.f * float(i), Dt, 14.f);
		const float In = ApexUI::EaseOutBack(Saturate(P.Age / 0.2f), 1.8f);
		const float FadeOut = Saturate((P.Life - P.Age) / 0.3f);
		const float Alpha = Saturate(P.Age / 0.05f) * FadeOut;
		const FVector2D TS = MeasureText(P.Text, FontSmall);
		const float ChipW = float(TS.X) + Sx(44);
		const float ChipH = Sy(34);
		const float X = RX - ChipW + (1.f - In) * Sx(140) + (1.f - FadeOut) * Sx(30);
		const float Y = Sy(P.Y);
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
	const float In = ApexUI::EaseOutCubic(T / 0.25f);
	const float Out = Saturate((BannerLife - T) / 0.35f);
	const float Y = Sy(206);

	if (HasTex(TexPopRibbon))
	{
		// Kit ribbon unrolling from the centre, the word slamming in on it.
		const FVector2D Full = TexSize(TexPopRibbon, 1.15f);
		const float RW = float(Full.X) * (0.25f + 0.75f * In);
		DrawTexRect(TexPopRibbon, W * 0.5f - RW * 0.5f, Y - float(Full.Y) * 0.5f, RW, float(Full.Y), FVector2D(0.f, 0.f), FVector2D(1.f, 1.f), WithA(FLinearColor::White, Out));
		const float Flash = FMath::Exp(-T * 8.f);
		if (Flash > 0.02f)
		{
			DrawTexRect(TexPopRibbon, W * 0.5f - RW * 0.5f, Y - float(Full.Y) * 0.5f, RW, float(Full.Y), FVector2D(0.f, 0.f), FVector2D(1.f, 1.f),
				FLinearColor(3.f, 3.f, 3.f, 0.5f * Flash * Out));
		}
		const float Scale = FMath::Lerp(1.5f, 1.f, ApexUI::EaseOutBack(Saturate(T / 0.2f), 2.f));
		DrawTextAt(BannerText, FontBanner, W * 0.5f, Y - Sy(2), WithA(FLinearColor::LerpUsingHSV(BannerColor, FLinearColor::White, 0.6f), Out), 0.5f, 0.5f, Scale);
		if (!BannerSub.IsEmpty())
		{
			DrawTextAt(BannerSub, FontSmall, W * 0.5f, Y + float(Full.Y) * 0.3f + Sy(14), WithA(BannerColor, Out * Saturate((T - 0.15f) / 0.2f)), 0.5f, 0.5f);
		}
		return;
	}

	const float BandH = Sy(96) * (0.4f + 0.6f * In);
	AddRect(0.f, Y - BandH * 0.5f, W, BandH, FLinearColor(0.004f, 0.008f, 0.03f, 0.72f * Out));
	AddRect(0.f, Y - BandH * 0.5f, W * In, Sy(3), WithA(BannerColor, Out));
	AddRect(W * (1.f - In), Y + BandH * 0.5f - Sy(3), W * In, Sy(3), WithA(BannerColor, Out));
	FlushTris();

	const float X = W * 0.5f - (1.f - In) * Sx(220) + (1.f - Out) * Sx(140);
	const float Scale = 1.f + 0.18f * (1.f - In);
	const float SubOffset = BannerSub.IsEmpty() ? 0.f : Sy(10);
	DrawTextAt(BannerText, FontBanner, X, Y - SubOffset, WithA(FLinearColor::White, Out), 0.5f, 0.5f, Scale);
	if (!BannerSub.IsEmpty())
	{
		DrawTextAt(BannerSub, FontSmall, X, Y + Sy(30), WithA(BannerColor, Out), 0.5f, 0.5f);
	}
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
		const float RingR = Sy(140) + G * Sy(900);
		const float RingT = Sy(30) * (1.f - Saturate(G / 1.1f));
		AddArc(C, FMath::Max(0.f, RingR - RingT), RingR, 0.f, 360.f, 72, Premul(ApexUI::HudAmber, 0.8f * Alpha), Premul(ApexUI::HudCyan, 0.8f * Alpha));
		FlushTris(SE_BLEND_Additive);
		if (HasTex(TexCountGo))
		{
			// GO! slams in, holds 0.6 s, then grows a little as it fades.
			const float Scale = 1.2f * FMath::Lerp(1.6f, 1.f, ApexUI::EaseOutBack(Saturate(G / 0.2f), 2.4f)) * (1.f + 0.25f * Saturate((G - 0.7f) / 0.4f));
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
	AddRect(0.f, 0.f, W, H, WithA(ApexUI::Danger, 0.2f * FMath::Exp(-T * 2.5f) + 0.05f));
	AddEdgeGlow(Sy(240), WithA(ApexUI::Danger, 0.55f * (0.75f + 0.25f * FMath::Sin(T * 9.f))));
	FlushTris();

	const float Shake = Sx(12) * FMath::Exp(-T * 4.f) * FMath::Sin(T * 64.f);
	const float Scale = 0.62f * (1.f + 0.6f * FMath::Exp(-T * 8.f));
	const FLinearColor Col = FLinearColor::LerpUsingHSV(FLinearColor::White, ApexUI::Danger, Saturate(T * 2.f) * 0.6f);
	DrawTextAt(Str.Wrecked, FontCountdown, W * 0.5f + Shake, H * 0.42f, Col, 0.5f, 0.5f, Scale);

	// Respawn progress (the car respawns ~2 s of game time after the wreck).
	const float GameT = World ? float(World->GetTimeSeconds()) - WreckGameTime : T;
	const float Progress = Saturate(GameT / 2.0f);
	const float BarW = Sx(320);
	const float BX = W * 0.5f - BarW * 0.5f;
	const float BY = H * 0.42f + Sy(78);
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

void AApexHUD::TogglePause()
{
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
	if (!PauseMenu.IsValid())
	{
		SAssignNew(PauseMenu, SApexPauseMenu)
			.WorldContext(this)
			.OnResume(FSimpleDelegate::CreateUObject(this, &AApexHUD::ClosePause))
			.OnRestart(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnRestartPressed))
			.OnQuit(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed));
	}
	PauseMenu->ResetForShow();
	AddOverlay(PauseMenu.ToSharedRef(), 30);
	UGameplayStatics::SetGamePaused(this, true);
	SetUIInput(PauseMenu);
	bPauseOpen = true;
}

void AApexHUD::ClosePause()
{
	if (!bPauseOpen)
	{
		return;
	}
	RemoveOverlay(PauseMenu);
	UGameplayStatics::SetGamePaused(this, false);
	SetGameInput();
	bPauseOpen = false;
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
		.OnGarage(FSimpleDelegate::CreateUObject(this, &AApexHUD::OnGaragePressed));
	AddOverlay(ResultsScreen.ToSharedRef(), 20);
	SetUIInput(ResultsScreen);
	bResultsOpen = true;
	NextResultsRefresh = Now + 0.5;
}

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
	if (bLeaving)
	{
		return;
	}
	bLeaving = true;
	RemoveOverlay(PauseMenu);
	RemoveOverlay(ResultsScreen);
	bPauseOpen = false;
	bResultsOpen = false;
	UGameplayStatics::SetGamePaused(this, false);
	SetGameInput();
	if (AApexRaceGameMode* GM = GetRaceMode())
	{
		GM->RestartRace();
	}
	else if (UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		GI->StartRace();
	}
}

void AApexHUD::OnGaragePressed()
{
	if (bLeaving)
	{
		return;
	}
	bLeaving = true;
	RemoveOverlay(PauseMenu);
	RemoveOverlay(ResultsScreen);
	bPauseOpen = false;
	bResultsOpen = false;
	UGameplayStatics::SetGamePaused(this, false);
	SetGameInput();
	if (AApexRaceGameMode* GM = GetRaceMode())
	{
		GM->QuitToMenu();
	}
	else if (UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		GI->ReturnToMenu();
	}
}

#undef LOCTEXT_NAMESPACE
