// NEON APEX — race HUD drawn procedurally on the Canvas, plus the Slate pause / results overlays
// (system 5: UI). Designed at 1920x1080 and scaled by Canvas->ClipY / 1080.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "Engine/Canvas.h"
#include "CanvasItem.h"
#include "Fonts/SlateFontInfo.h"
#include "ApexTypes.h"
#include "ApexHUD.generated.h"

class AApexVehicle;
class AApexTrack;
class AApexRaceGameMode;
class AApexRaceGameState;
class SApexPauseMenu;
class SApexResultsScreen;
class SWidget;
class UFont;
class UTexture2D;
struct FApexResultRow;

/** One event callout. Major ones are a kit banner (or the blank ribbon with Text) in the upper-centre stack with
 *  a score line (Sub) under it; minor ones (overtake, boost, slipstream, shortcut) are small chips on the right. */
struct FApexHudPopup
{
	FText Text;
	FText Sub;
	FLinearColor Color = FLinearColor::White;
	float Scale = 1.f;
	float Age = 0.f;
	float Life = 1.9f;
	float Y = 0.f;          // design units (1080-high space), eased toward its slot
	float Punch = 0.f;      // re-trigger punch (combo update), decays
	int32 Banner = -1;      // kit texture id (EHudTex) or -1 for the ribbon + Text
	bool bMinor = false;
	EApexScoreEvent Tag = EApexScoreEvent::None;
};

/** A HUD font at the current resolution plus per-character advances for allocation-free text. */
struct FApexHudFont
{
	FSlateFontInfo Info;
	float Advance[128] = {};
	float DigitAdvance = 0.f;
	float Height = 0.f;
	/** Scale applied to CanvasFont glyphs (0 = draw with the Slate runtime font path). */
	float CanvasScale = 0.f;
};

/** Static HUD labels, built once in BeginPlay (no LOCTEXT in the per-frame path). */
struct FApexHudStrings
{
	FText Position, Lap, Time, LapTime, Best, Kmh, Nitro, ShockReady, Tap, Perfect, Burning, Shockwave;
	FText WrongWay, TurnAround, Wrecked, Respawning, Go, FinalLap, Finish, Drift, Air;
};

UCLASS()
class NEONAPEX_API AApexHUD : public AHUD
{
	GENERATED_BODY()

public:
	AApexHUD();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void DrawHUD() override;

	// --- Contract API ---
	/** Opens / closes the pause menu (Slate overlay, pauses the game, UI-only input). */
	UFUNCTION(BlueprintCallable, Category = "Apex|HUD") void TogglePause();
	/** Shows the results screen (idempotent). Called by the race game mode ~8 s after the player finishes. */
	UFUNCTION(BlueprintCallable, Category = "Apex|HUD") void ShowResults();
	/** Pushes a popup onto the centre-right event stack. */
	UFUNCTION(BlueprintCallable, Category = "Apex|HUD") void PushPopup(const FText& Text, FLinearColor Color, float Scale = 1.f);

	bool IsPauseMenuOpen() const { return bPauseOpen; }
	bool IsResultsOpen() const { return bResultsOpen; }

protected:
	UFUNCTION() void HandleScoreEvent(EApexScoreEvent Event, float Value);
	UFUNCTION() void HandleRaceEvent(EApexScoreEvent Event, float Value);

private:
	enum EHudFont : int32
	{
		FontCountdown,
		FontSpeed,
		FontTime,
		FontPosition,
		FontBanner,
		FontPopup,
		FontMedium,
		FontSmall,
		FontTiny,
		FontNum
	};

	// --- Setup / bindings ---
	void BuildStrings();
	void BuildFonts();
	void RefreshBindings();
	void TryBuildMinimap();
	void UnbindAll();
	void OnGameplayEvent(EApexScoreEvent Event, float Value, bool bFromRace);
	void PushTaggedPopup(const FText& Text, const FLinearColor& Color, float Scale, EApexScoreEvent Tag);
	/** Major callout: kit banner (Banner >= 0) or ribbon + Text, with a score line under it. */
	void PushCallout(int32 Banner, const FText& Text, const FText& Sub, const FLinearColor& Color, float Scale, EApexScoreEvent Tag);
	void LoadKit();
	void ShowBanner(const FText& Text, const FText& Sub, const FLinearColor& Color, float Life);

	// --- State ---
	AApexRaceGameState* GetRaceState() const;
	AApexRaceGameMode* GetRaceMode() const;
	EApexRacePhase GetPhase() const;
	void UpdateRaceState(const struct FApexRacerStanding* Me, EApexRacePhase Phase, int32 TotalLaps);
	void UpdateWrongWay(AApexVehicle* V, const struct FApexRacerStanding* Me, EApexRacePhase Phase);

	// --- Draw passes ---
	void DrawSpeedLines(AApexVehicle* V);
	void DrawScreenFlashes(AApexVehicle* V);
	void DrawPositionBlock(const struct FApexRacerStanding* Me, int32 NumRacers, int32 TotalLaps);
	void DrawTimeBlock(const struct FApexRacerStanding* Me, float RaceTime);
	void DrawMinimap(AApexVehicle* V);
	void DrawProgressBar(const struct FApexRacerStanding* Me, int32 TotalLaps);
	void DrawSpeedo(AApexVehicle* V);
	void DrawNitro(AApexVehicle* V);
	void DrawDriftAndAir(AApexVehicle* V);
	void DrawPopups();
	void DrawMinorPopups();
	void DrawBanner();
	void DrawWrongWay();
	void DrawCountdown(EApexRacePhase Phase);
	void DrawWreck(AApexVehicle* V);
	void DrawPreRace(EApexRacePhase Phase);
	void DrawFinished(EApexRacePhase Phase, const struct FApexRacerStanding* Me);

	// --- Primitive helpers (triangles are batched into TriBatch, flushed per layer) ---
	FORCEINLINE float Sx(float X) const { return X * S; }
	FORCEINLINE float Sy(float Y) const { return Y * S; }
	FORCEINLINE float Rx(float FromRight) const { return W - FromRight * S; }
	void AddTri(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FLinearColor& CA, const FLinearColor& CB, const FLinearColor& CC);
	void AddQuad(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FVector2D& D, const FLinearColor& Col);
	void AddQuadGradient(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FVector2D& D,
		const FLinearColor& CA, const FLinearColor& CB, const FLinearColor& CC, const FLinearColor& CD);
	void AddRect(float X, float Y, float RW, float RH, const FLinearColor& Col);
	void AddSkewRect(float X, float Y, float RW, float RH, float Skew, const FLinearColor& Col);
	void AddLine(const FVector2D& A, const FVector2D& B, float Thickness, const FLinearColor& Col);
	void AddArc(const FVector2D& Center, float InnerR, float OuterR, float StartDeg, float EndDeg, int32 Segments, const FLinearColor& ColA, const FLinearColor& ColB);
	void AddDisc(const FVector2D& Center, float Radius, int32 Segments, const FLinearColor& Col);
	void AddEdgeGlow(float Thickness, const FLinearColor& Col);
	void FlushTris(ESimpleElementBlendMode Blend = SE_BLEND_Translucent);

	// --- HUD kit textures (assets-src ui/hud, authored @2x: Scale 1 = half the pixel size at 1080p) ---
	enum EHudTex : int32
	{
		TexSpeedoRing, TexSpeedoTicksOff, TexSpeedoTicksOn, TexSpeedoNeedle, TexSpeedoHub,
		TexNitroFrame, TexNitroFill1, TexNitroFill2, TexNitroFill3, TexNitroGlow1, TexNitroGlow2, TexNitroGlow3,
		TexPos1, TexPos2, TexPos3, TexPos4, TexPos5, TexPos6, TexPos7, TexPos8, TexPosBlank,
		TexLapFrame,
		TexMapFrame, TexMapPlayer, TexMapRival, TexMapTarget,
		TexPopNearMiss, TexPopTakedown, TexPopDrift, TexPopPerfect, TexPopAirtime, TexPopBarrel, TexPopRibbon,
		TexCount3, TexCount2, TexCount1, TexCountGo,
		TexNum
	};
	bool HasTex(int32 Id) const;
	/** Kit texture size in screen pixels at Scale (kit pixels * 0.5 * S * Scale). */
	FVector2D TexSize(int32 Id, float Scale = 1.f) const;
	void DrawTexCentered(int32 Id, const FVector2D& Center, float Scale, const FLinearColor& Tint, float RotDeg = 0.f);
	/** Draw a sub-rectangle of a texture (UV0..UV1) into a screen rectangle. */
	void DrawTexRect(int32 Id, float X, float Y, float RW, float RH, const FVector2D& UV0, const FVector2D& UV1, const FLinearColor& Tint);
	/** Textured wedge (clockwise from 12 o'clock, degrees) of a square texture centred at Center: reveals radial art. */
	void DrawTexWedge(int32 Id, const FVector2D& Center, float Scale, float StartDeg, float EndDeg, const FLinearColor& Tint);

	FVector2D MeasureText(const FText& Text, int32 Font) const;
	void DrawTextAt(const FText& Text, int32 Font, float X, float Y, const FLinearColor& Color, float AlignX = 0.f, float AlignY = 0.f, float Scale = 1.f, bool bShadow = true);
	/** Allocation-free ASCII drawing with tabular digits (for numbers that change every frame). Returns width. */
	float DrawAscii(const TCHAR* Str, int32 Font, float X, float Y, const FLinearColor& Color, float AlignX = 0.f, float AlignY = 0.f, float Scale = 1.f, bool bShadow = true);
	float MeasureAscii(const TCHAR* Str, int32 Font, float Scale = 1.f) const;

	// --- Overlays ---
	void OpenPause();
	void ClosePause();
	void SetUIInput(TSharedPtr<SWidget> Focus);
	void SetGameInput();
	void AddOverlay(const TSharedRef<SWidget>& Widget, int32 ZOrder);
	void RemoveOverlay(const TSharedPtr<SWidget>& Widget);
	void BuildResultRows(TArray<FApexResultRow>& OutRows, uint32& OutHash) const;
	FApexRaceResult GatherResult() const;
	void RefreshResults();
	void OnRestartPressed();
	void OnGaragePressed();

	// --- Bindings ---
	TWeakObjectPtr<AApexVehicle> BoundVehicle;
	TWeakObjectPtr<AApexRaceGameMode> BoundGameMode;

	// --- Frame ---
	double Now = 0.0;           // UI clock (seconds): real time minus time spent paused
	double LastRealTime = 0.0;  // World real time at the previous DrawHUD
	float Dt = 0.f;
	float W = 1920.f;
	float H = 1080.f;
	float S = 1.f;
	bool bFirstFrame = true;

	// --- Fonts / text ---
	FApexHudFont Fonts[FontNum];
	float FontScaleBuilt = -1.f;
	/** Offline distance-field font used for all HUD text. Canvas text through the Slate runtime font cache draws nothing
	 *  on Metal SM6 here (UE 5.9, verified in PIE and -game), so HUD text goes through a pre-baked UFont instead. */
	UPROPERTY(Transient) TObjectPtr<UFont> CanvasFont;
	TArray<FText> AsciiText;          // one FText per printable ASCII char, built once

	FApexHudStrings Str;

	// --- Batching ---
	TArray<FCanvasUVTri> TriBatch;
	TArray<FCanvasUVTri> TexTriBatch;

	// --- Kit textures (rooted by ApexUI::HudTexture; null = not imported, procedural fallback) ---
	UTexture2D* Kit[TexNum] = {};
	bool bKitLoaded = false;

	// --- Minimap ---
	TArray<FVector2D> MapPoints;      // world XY along the main spline
	TArray<FVector2D> MapScratch;     // per-frame transformed points (reused)
	bool bMapBuilt = false;
	double NextMapAttempt = 0.0;
	float MapZoom = 50000.f;
	FLinearColor MapColor = FLinearColor(0.f, 0.88f, 1.f);

	// --- Popups (fixed ring, newest first; no allocation when events fire) ---
	static constexpr int32 MaxPopups = 4;
	FApexHudPopup Popups[MaxPopups];
	int32 NumPopups = 0;
	static constexpr int32 MaxMinor = 4;
	FApexHudPopup Minor[MaxMinor];
	int32 NumMinor = 0;
	EApexScoreEvent LastEvent = EApexScoreEvent::None;
	float LastEventValue = 0.f;
	bool bLastEventFromRace = false;
	double LastEventTime = -100.0;
	int32 NearMissChain = 0;
	double LastNearMissTime = -100.0;
	double LastSlipstreamPopup = -100.0;
	double LastBoostPopup = -100.0;

	// --- Speed / nitro ---
	float DisplaySpeed = 0.f;
	float DisplayNitro = 0.f;
	float SpeedLineAmt = 0.f;
	EApexNitroTier LastTier = EApexNitroTier::Off;
	double ShockTime = -100.0;
	double TakedownFlashTime = -100.0;
	double PerfectFlashTime = -100.0;
	int32 LastNitroLevel = 0;         // charged thirds of the bar (0..3)
	double NitroLevelTime = -100.0;
	static constexpr int32 NumSpeedLines = 56;
	float LineAngle[NumSpeedLines] = {};
	float LinePhase[NumSpeedLines] = {};
	float LineSpeed[NumSpeedLines] = {};
	float LineLen[NumSpeedLines] = {};

	// --- Drift / air ---
	float DriftAlpha = 0.f;
	float LastDriftScore = 0.f;
	bool bHudWasDrifting = false;
	int32 DriftChainCount = 0;       // mirrors the car's chain count (drifts linked inside the chain window)
	float LastDriftMult = 1.f;
	double DriftMultChangeTime = -100.0;
	float AirAlpha = 0.f;
	float LastAirTime = 0.f;

	// --- Race flow ---
	EApexRacePhase LastPhase = EApexRacePhase::PreRace;
	double PhaseStartTime = 0.0;
	int32 LastCountdown = -2;
	double CountdownChangeTime = -100.0;
	double GoTime = -100.0;
	int32 LastLap = -1;
	int32 LastPosition = 0;
	double PositionChangeTime = -100.0;
	bool bPositionImproved = false;
	float ProgressLapLength = 0.f;
	FText BannerText;
	FText BannerSub;
	FLinearColor BannerColor = FLinearColor::White;
	double BannerTime = -100.0;
	float BannerLife = 2.6f;
	FText PreRaceTitle;
	FText PreRaceSub;
	FText FinishText;
	double FinishedSince = -1.0;

	// --- apex.HUD.Demo self-test (display only) ---
	void TickDemo(EApexRacePhase Phase);
	double NextDemoTime = 0.0;
	int32 DemoStep = 0;
	double DemoDriftStart = -100.0;
	double DemoWrongWayUntil = -100.0;
	double DemoNitroStart = -100.0;
	double DemoFinishStart = -100.0;

	// --- Wrong way / wreck ---
	double NextWrongWayCheck = 0.0;
	float WrongWayAccum = 0.f;
	float RightWayAccum = 0.f;
	bool bWrongWay = false;
	double WrongWayStart = 0.0;
	bool bWasWrecked = false;
	double WreckRealTime = -100.0;
	float WreckGameTime = 0.f;

	// --- Overlays ---
	TSharedPtr<SApexPauseMenu> PauseMenu;
	TSharedPtr<SApexResultsScreen> ResultsScreen;
	bool bPauseOpen = false;
	bool bResultsOpen = false;
	bool bLeaving = false;
	double NextResultsRefresh = 0.0;
	uint32 ResultsHash = 0;
	int32 ResultsCreditsShown = -1;
};
