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
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "RenderUtils.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Fonts/FontMeasure.h"
#include "Math/RandomStream.h"
#include "Misc/CString.h"

#define LOCTEXT_NAMESPACE "ApexHUD"

namespace
{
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
		{ EApexFont::Display, 64.f },  // FontSpeed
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
			// Display faces are condensed in the Slate design; tighten the advance a little to keep the layout.
			const float Tight = (Defs[F].Face == EApexFont::Display) ? 0.92f : 1.f;
			for (int32 C = 32; C < 127; ++C)
			{
				float GlyphW = 0.f, GlyphH = 0.f;
				CanvasFont->GetCharSize(TCHAR(C), GlyphW, GlyphH);
				Font.Advance[C] = GlyphW * Font.CanvasScale * Tight;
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
	PushTaggedPopup(Text, Color, Scale, EApexScoreEvent::None);
}

void AApexHUD::PushTaggedPopup(const FText& Text, const FLinearColor& Color, float Scale, EApexScoreEvent Tag)
{
	if (Text.IsEmpty())
	{
		return;
	}
	const float SpacingD = 62.f;
	const float BaseYD = 360.f;
	// Shift everything down one slot; the oldest falls off the end.
	const int32 Keep = FMath::Min(NumPopups, MaxPopups - 1);
	for (int32 i = Keep; i > 0; --i)
	{
		Popups[i] = Popups[i - 1];
	}
	NumPopups = Keep + 1;

	FApexHudPopup& P = Popups[0];
	P.Text = Text;
	P.Color = Color;
	P.Scale = FMath::Clamp(Scale, 0.6f, 1.8f);
	P.Age = 0.f;
	P.Life = 1.8f + 0.35f * FMath::Max(0.f, P.Scale - 1.f);
	P.Y = BaseYD - SpacingD;  // drops in from above its slot
	P.Punch = 0.f;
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
		const FText T = NearMissChain > 1
			? FText::Format(LOCTEXT("NearMissChain", "NEAR MISS x{0}  +150"), FText::AsNumber(NearMissChain))
			: LOCTEXT("NearMiss", "NEAR MISS  +150");
		// Chain into the live near-miss popup instead of stacking a new line.
		for (int32 i = 0; i < NumPopups; ++i)
		{
			FApexHudPopup& P = Popups[i];
			if (P.Tag == EApexScoreEvent::NearMiss && P.Age < P.Life - 0.3f)
			{
				P.Text = T;
				P.Age = FMath::Min(P.Age, 0.3f);
				P.Punch = 1.f;
				P.Scale = FMath::Min(1.f + 0.06f * float(NearMissChain), 1.4f);
				return;
			}
		}
		PushTaggedPopup(T, ApexUI::Cyan, 1.f, EApexScoreEvent::NearMiss);
		break;
	}
	case EApexScoreEvent::Takedown:
		PushTaggedPopup(LOCTEXT("Takedown", "TAKEDOWN!  +500"), ApexUI::Magenta, 1.3f, Event);
		TakedownFlashTime = Now;
		break;
	case EApexScoreEvent::KnockdownCombo:
	{
		const int32 Combo = FMath::RoundToInt(Value);
		if (Combo >= 2)
		{
			PushTaggedPopup(FText::Format(LOCTEXT("Knockdown", "KNOCKDOWN x{0}"), FText::AsNumber(Combo)), ApexUI::Gold, 1.45f, Event);
			TakedownFlashTime = Now;
		}
		break;
	}
	case EApexScoreEvent::Drift:
		if (Value >= 1.f)
		{
			const FLinearColor DriftColor = FLinearColor::LerpUsingHSV(ApexUI::Magenta, ApexUI::Violet, 0.4f);
			PushTaggedPopup(FText::Format(LOCTEXT("DriftPopup", "DRIFT  {0}"), FText::AsNumber(FMath::RoundToInt(Value))),
				DriftColor, FMath::Clamp(0.95f + Value / 8000.f, 0.95f, 1.45f), Event);
		}
		break;
	case EApexScoreEvent::BarrelRoll:
		PushTaggedPopup(LOCTEXT("BarrelRoll", "BARREL ROLL!  +400"), ApexUI::Gold, 1.25f, Event);
		break;
	case EApexScoreEvent::FlatSpin:
		PushTaggedPopup(LOCTEXT("FlatSpin", "FLAT SPIN!  +300"), ApexUI::Gold, 1.15f, Event);
		break;
	case EApexScoreEvent::BigAir:
		PushTaggedPopup(FText::Format(LOCTEXT("BigAir", "BIG AIR {0}s  +{1}"), FText::AsNumber(Value, &OneDecimal), FText::AsNumber(FMath::RoundToInt(Value * 100.f))),
			ApexUI::Cyan, 1.1f, Event);
		break;
	case EApexScoreEvent::PerfectNitro:
		PushTaggedPopup(LOCTEXT("PerfectNitro", "PERFECT NITRO  +100"), ApexUI::NitroBlue, 1.15f, Event);
		PerfectFlashTime = Now;
		break;
	case EApexScoreEvent::Shockwave:
		PushTaggedPopup(LOCTEXT("Shockwave", "SHOCKWAVE!  +250"), ApexUI::Magenta, 1.45f, Event);
		if (Now - ShockTime > 0.5)
		{
			ShockTime = Now;
		}
		break;
	case EApexScoreEvent::Overtake:
		PushTaggedPopup(FText::Format(LOCTEXT("Overtake", "OVERTAKE  +{0}"), FText::AsNumber(Value > 0.f ? FMath::RoundToInt(Value) : 50)), ApexUI::Success, 0.95f, Event);
		break;
	case EApexScoreEvent::Shortcut:
		PushTaggedPopup(FText::Format(LOCTEXT("Shortcut", "SHORTCUT  +{0}"), FText::AsNumber(Value > 0.f ? FMath::RoundToInt(Value) : 200)), ApexUI::Cyan, 1.05f, Event);
		break;
	case EApexScoreEvent::BoostPad:
		if (Now - LastBoostPopup > 1.2)
		{
			LastBoostPopup = Now;
			PushTaggedPopup(LOCTEXT("Boost", "BOOST"), ApexUI::Orange, 0.85f, Event);
		}
		break;
	case EApexScoreEvent::Slipstream:
		if (Now - LastSlipstreamPopup > 5.0)
		{
			LastSlipstreamPopup = Now;
			PushTaggedPopup(LOCTEXT("Slipstream", "SLIPSTREAM"), ApexUI::Cyan, 0.85f, Event);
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
		if (V)
		{
			DrawMinimap(V);
			DrawSpeedo(V);
			DrawNitro(V);
			DrawDriftAndAir(V);
		}
	}
	DrawPopups();
	DrawBanner();
	DrawWrongWay();
	DrawCountdown(Phase);
	if (V)
	{
		DrawWreck(V);
	}
	DrawFinished(Phase, Me);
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
	TCHAR Buf[16];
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
	const float RX = W - Sx(40);
	const float LX = RX - Sx(290);
	AddSkewRect(LX, Sy(34), Sx(290), Sy(132), Sx(16), WithA(ApexUI::PanelNavy, 0.6f));
	AddSkewRect(RX + Sx(8), Sy(34), Sx(6), Sy(132), Sx(16), ApexUI::Cyan);
	FlushTris();

	TCHAR Buf[32];
	const float LabelX = LX + Sx(28);
	const float ValueX = RX - Sx(14);

	DrawTextAt(Str.Time, FontTiny, LabelX, Sy(66), ApexUI::Cyan, 0.f, 0.5f, 1.f, false);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), RaceTime);
	DrawAscii(Buf, FontMedium, ValueX, Sy(66), FLinearColor::White, 1.f, 0.5f);

	float LapTime = 0.f;
	float Best = 0.f;
	if (Me)
	{
		LapTime = Me->bFinished ? 0.f : FMath::Max(0.f, RaceTime - Me->CurrentLapStart);
		Best = Me->BestLap;
	}
	DrawTextAt(Str.LapTime, FontTiny, LabelX, Sy(112), ApexUI::TextDim, 0.f, 0.5f, 1.f, false);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), LapTime);
	DrawAscii(Buf, FontSmall, ValueX, Sy(112), FLinearColor::White, 1.f, 0.5f);

	DrawTextAt(Str.Best, FontTiny, LabelX, Sy(142), ApexUI::TextDim, 0.f, 0.5f, 1.f, false);
	ApexUI::FormatRaceTimeBuf(Buf, UE_ARRAY_COUNT(Buf), Best);
	DrawAscii(Buf, FontSmall, ValueX, Sy(142), Best > 0.f ? ApexUI::Gold : ApexUI::TextFaint, 1.f, 0.5f);
}

void AApexHUD::DrawMinimap(AApexVehicle* V)
{
	const FVector2D C(Sx(190), H - Sy(190));
	const float R = Sx(150);
	AddDisc(C, R + Sx(3), 56, WithA(ApexUI::Cyan, 0.45f));
	AddDisc(C, R, 56, FLinearColor(0.004f, 0.008f, 0.03f, 0.78f));
	FlushTris();
	if (!bMapBuilt || MapPoints.Num() < 3)
	{
		return;
	}

	// Zoom out with speed so you can see what is coming.
	const float SpeedFrac = Saturate(V->GetSpeedKmh() / FMath::Max(V->GetTopSpeedKmh(), 100.f));
	MapZoom = FMath::FInterpTo(MapZoom, FMath::Lerp(42000.f, 78000.f, SpeedFrac), Dt, 1.5f);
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
		const float Thick = Pass == 0 ? Sx(11) : Sx(5.5f);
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

	// Rivals: diamonds in their paint; pinned to the rim when out of range.
	if (const AApexRaceGameState* GS = GetRaceState())
	{
		for (const FApexRacerStanding& St : GS->Standings)
		{
			const AApexVehicle* Other = St.Vehicle.Get();
			if (!Other || St.bIsPlayer || Other == V)
			{
				continue;
			}
			const FVector OL = Other->GetActorLocation();
			const FVector2D D = FVector2D(OL.X, OL.Y) - Origin;
			FVector2D P(FVector2D::DotProduct(D, Right) * K, -FVector2D::DotProduct(D, Fwd) * K);
			const double Len = P.Size();
			const bool bEdge = Len > ClipR * 0.95;
			if (bEdge)
			{
				P = P / Len * (ClipR * 0.95);
			}
			const float Sz = bEdge ? Sx(4.5f) : Sx(6.5f);
			const float Alpha = bEdge ? 0.6f : 1.f;
			const FLinearColor Col = WithA(FLinearColor::LerpUsingHSV(Other->GetPaint(), FLinearColor::White, 0.25f), Alpha);
			const FVector2D Q = C + P;
			const float O = Sz + Sx(1.5f);
			AddQuad(Q + FVector2D(0, -O), Q + FVector2D(O, 0), Q + FVector2D(0, O), Q + FVector2D(-O, 0), FLinearColor(0.f, 0.f, 0.f, 0.85f * Alpha));
			AddQuad(Q + FVector2D(0, -Sz), Q + FVector2D(Sz, 0), Q + FVector2D(0, Sz), Q + FVector2D(-Sz, 0), Col);
		}
	}

	// Player arrow (always points up).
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
	const FVector2D C(W - Sx(235), H - Sy(230));
	const float R = Sx(150);
	const float Th = Sx(15);
	const float Speed = FMath::Max(0.f, V->GetSpeedKmh());
	DisplaySpeed = FMath::FInterpTo(DisplaySpeed, Speed, Dt, 14.f);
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

	// Live drift chain meter, bottom centre.
	const float Score = V->GetDriftChainScore();
	const bool bDrift = V->IsDrifting() && Score >= 1.f;
	DriftAlpha = FMath::FInterpTo(DriftAlpha, bDrift ? 1.f : 0.f, Dt, bDrift ? 12.f : 5.f);
	if (bDrift)
	{
		LastDriftScore = Score;
	}
	if (DriftAlpha > 0.02f)
	{
		const float CX = W * 0.5f;
		const float CY = H - Sy(200);
		const FLinearColor DriftCol = FLinearColor::LerpUsingHSV(ApexUI::Magenta, ApexUI::Violet, 0.35f);
		const float BarW = Sx(240);
		const float Angle01 = Saturate(V->GetDriftAngle() / 40.f);
		AddSkewRect(CX - BarW * 0.5f, CY + Sy(34), BarW, Sy(6), Sx(3), FLinearColor(0.01f, 0.02f, 0.06f, 0.8f * DriftAlpha));
		AddSkewRect(CX - BarW * 0.5f, CY + Sy(34), BarW * Angle01, Sy(6), Sx(3), WithA(FLinearColor::LerpUsingHSV(ApexUI::Cyan, DriftCol, Angle01), DriftAlpha));
		FlushTris();
		DrawTextAt(Str.Drift, FontSmall, CX, CY - Sy(40), WithA(DriftCol, DriftAlpha), 0.5f, 0.5f);
		FormatGroupedInt(Buf, UE_ARRAY_COUNT(Buf), FMath::RoundToInt(LastDriftScore));
		const float Throb = bDrift ? 1.f + 0.03f * FMath::Sin(float(Now) * 18.f) : 1.f;
		DrawAscii(Buf, FontBanner, CX, CY, WithA(FLinearColor::White, DriftAlpha), 0.5f, 0.5f, Throb);
	}

	// Hang-time counter, upper centre.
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
		const float CY = Sy(240);
		const bool bBig = LastAirTime > 1.2f;
		const FLinearColor Col = bBig ? ApexUI::Gold : ApexUI::Cyan;
		DrawTextAt(Str.Air, FontSmall, CX, CY - Sy(30), WithA(Col, AirAlpha), 0.5f, 0.5f);
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%.1fs"), LastAirTime);
		DrawAscii(Buf, FontPopup, CX, CY, WithA(FLinearColor::White, AirAlpha), 0.5f, 0.5f, bBig ? 1.15f : 1.f);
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

	const float BaseX = W * 0.5f + Sx(330);
	const float BaseYD = 360.f;
	const float SpacingD = 62.f;

	struct FLayout { float X, Y, Scale, Alpha, TW, TH; };
	FLayout Lay[MaxPopups];

	for (int32 i = 0; i < NumPopups; ++i)
	{
		FApexHudPopup& P = Popups[i];
		const float TargetY = BaseYD + SpacingD * float(i);
		P.Y = FMath::FInterpTo(P.Y, TargetY, Dt, 12.f);
		P.Punch = FMath::Max(0.f, P.Punch - Dt * 4.f);

		const float InT = P.Age / 0.22f;
		const float Pop = InT < 1.f ? ApexUI::EaseOutBack(InT, 2.4f) : 1.f;
		const float Scale = FMath::Max(0.05f, P.Scale * Pop * (1.f + 0.25f * P.Punch));
		const float FadeIn = Saturate(P.Age / 0.06f);
		const float FadeOut = Saturate((P.Life - P.Age) / 0.4f);
		const float Alpha = FadeIn * FadeOut;
		const float Slide = -(1.f - ApexUI::EaseOutCubic(P.Age / 0.2f)) * Sx(80) + (1.f - FadeOut) * Sx(50);

		const FVector2D Size = MeasureText(P.Text, FontPopup) * Scale;
		FLayout& L = Lay[i];
		L.X = BaseX + Slide;
		L.Y = Sy(P.Y);
		L.Scale = Scale;
		L.Alpha = Alpha;
		L.TW = float(Size.X);
		L.TH = float(Size.Y);

		AddSkewRect(L.X - Sx(16), L.Y - L.TH * 0.55f, L.TW + Sx(40), L.TH * 1.1f, Sx(12), WithA(P.Color, 0.16f * Alpha));
		AddSkewRect(L.X - Sx(24), L.Y - L.TH * 0.55f, Sx(5), L.TH * 1.1f, Sx(12), WithA(P.Color, Alpha));
	}
	FlushTris();

	for (int32 i = 0; i < NumPopups; ++i)
	{
		const FApexHudPopup& P = Popups[i];
		const FLayout& L = Lay[i];
		const FLinearColor TextCol = WithA(FLinearColor::LerpUsingHSV(P.Color, FLinearColor::White, 0.3f), L.Alpha);
		DrawTextAt(P.Text, FontPopup, L.X, L.Y, TextCol, 0.f, 0.5f, L.Scale);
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
	const float Y = H * 0.27f;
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
		const float Scale = 1.f + 1.1f * FMath::Exp(-T * 10.f);
		const float Alpha = Saturate(1.f - (T - 0.7f) / 0.3f);
		const FLinearColor Col = LastCountdown >= 3 ? ApexUI::Magenta : (LastCountdown == 2 ? ApexUI::Gold : ApexUI::Cyan);

		const float RingR = Sy(110) + T * Sy(280);
		const float RingT = Sy(14) * (1.f - Saturate(T));
		AddArc(C, FMath::Max(0.f, RingR - RingT), RingR, 0.f, 360.f, 64, Premul(Col, 0.7f * Alpha), Premul(Col, 0.7f * Alpha));
		FlushTris(SE_BLEND_Additive);

		TCHAR Buf[8];
		FCString::Snprintf(Buf, UE_ARRAY_COUNT(Buf), TEXT("%d"), LastCountdown);
		DrawAscii(Buf, FontCountdown, float(C.X), float(C.Y), WithA(Col, Alpha), 0.5f, 0.5f, Scale);
	}

	const float G = float(Now - GoTime);
	if (G >= 0.f && G < 1.1f)
	{
		const float Scale = 1.f + 1.3f * FMath::Exp(-G * 9.f);
		const float Alpha = Saturate(1.f - (G - 0.7f) / 0.4f);
		const float RingR = Sy(140) + G * Sy(900);
		const float RingT = Sy(30) * (1.f - Saturate(G / 1.1f));
		AddArc(C, FMath::Max(0.f, RingR - RingT), RingR, 0.f, 360.f, 72, Premul(ApexUI::Success, 0.8f * Alpha), Premul(ApexUI::Cyan, 0.8f * Alpha));
		FlushTris(SE_BLEND_Additive);
		DrawTextAt(Str.Go, FontCountdown, float(C.X), float(C.Y), WithA(ApexUI::Success, Alpha), 0.5f, 0.5f, Scale);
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

	AddRect(0.f, Y - BandH * 0.5f, W, BandH, FLinearColor(0.004f, 0.008f, 0.03f, 0.75f));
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
