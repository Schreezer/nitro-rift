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

class FApexOnline;
class AApexVehicle;
class AApexTrack;
class AApexRaceGameMode;
class AApexRaceGameState;
class SApexPauseMenu;
class SApexResultsScreen;
class SApexMenuRoot;
class SApexLoadingCover;
class SWidget;
struct FApexHudTextList;
class UTexture2D;
struct FApexResultRow;

/** One event callout. Major ones (takedown, stunts, drift, nitro) are shown one at a time on one line under the progress
 *  strip, over the sky, and wait their turn; minor ones (overtake, boost, slipstream, shortcut) are small chips on the right. */
struct FApexHudPopup
{
	FText Text;
	FText Sub;
	FLinearColor Color = FLinearColor::White;
	float Scale = 1.f;
	float Age = 0.f;
	float Life = 1.9f;
	float Y = 0.f;          // chips: design units (1080-high space), eased toward its slot
	float Punch = 0.f;      // re-trigger punch (combo update), decays
	int32 Priority = 0;     // when the queue is full the least important one waiting is dropped
	double QueuedAt = 0.0;  // a callout that waited too long is not shown: it would no longer be about what you see
	EApexScoreEvent Tag = EApexScoreEvent::None;
};

/** A HUD font at the current resolution plus per-character advances for allocation-free text. */
struct FApexHudFont
{
	FSlateFontInfo Info;
	float Advance[128] = {};
	float DigitAdvance = 0.f;
	float Height = 0.f;
	/** Same face with a thin dark outline, drawn under the text as a soft edge. */
	FSlateFontInfo Shadow;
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
	virtual void PostRender() override;
	virtual void DrawHUD() override;

	// --- Contract API ---
	/** Opens / closes the pause menu (Slate overlay, pauses the game, UI-only input). */
	UFUNCTION(BlueprintCallable, Category = "Apex|HUD") void TogglePause();
	/** Shows the results screen (idempotent). Called by the race game mode ~8 s after the player finishes. */
	UFUNCTION(BlueprintCallable, Category = "Apex|HUD") void ShowResults();
	/** Queues a callout. */
	UFUNCTION(BlueprintCallable, Category = "Apex|HUD") void PushPopup(const FText& Text, FLinearColor Color, float Scale = 1.f);

	bool IsPauseMenuOpen() const { return bPauseOpen; }
#if !UE_BUILD_SHIPPING
	void ScriptResultKey(const FKey& Key);
#endif
	bool IsResultsOpen() const { return bResultsOpen; }

protected:
	UFUNCTION() void HandleScoreEvent(EApexScoreEvent Event, float Value);
	UFUNCTION() void HandleRaceEvent(EApexScoreEvent Event, float Value);
	void HandleVictim(AActor* Victim, bool bRival);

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
		FontTag,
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
	/** Major callout: a word and what it was worth. */
	void PushCallout(const FText& Text, const FText& Sub, const FLinearColor& Color, int32 Priority, EApexScoreEvent Tag);
	/** The one look of every callout and banner: a leaning night-glass plate with an accent edge. Open 0..1 = unrolled. */
	void DrawPlate(const FText& Text, const FText& Sub, const FLinearColor& Color, float CenterY, float Open, float Alpha, float Flash, bool bBig);
	void LoadKit();
	void ShowBanner(const FText& Text, const FText& Sub, const FLinearColor& Color, float Life);

	// --- State ---
	AApexRaceGameState* GetRaceState() const;
	AApexRaceGameMode* GetRaceMode() const;
	EApexRacePhase GetPhase() const;
	void UpdateRaceState(const struct FApexRacerStanding* Me, EApexRacePhase Phase, int32 TotalLaps);
	void UpdateWrongWay(AApexVehicle* V, const struct FApexRacerStanding* Me, EApexRacePhase Phase);

	// --- Draw passes ---
	void DrawScreenFlashes(AApexVehicle* V);
	void DrawPositionBlock(const struct FApexRacerStanding* Me, int32 NumRacers, int32 TotalLaps);
	void DrawTimeBlock(const struct FApexRacerStanding* Me, float RaceTime);
	void DrawMinimap(AApexVehicle* V, bool bOnline);
	void DrawProgressBar(const struct FApexRacerStanding* Me, int32 TotalLaps);
	/** Bottom right: speed, speed strip, nitro bar and its state. */
	void DrawDrivePanel(AApexVehicle* V);
	/** Place numbers over the rivals in view, and an arrow for a car right behind. */
	void DrawRivalTags(AApexVehicle* V, const struct FApexRacerStanding* Me, bool bOnline);
	void DrawDriftAndAir(AApexVehicle* V);
	void DrawPopups();
	void DrawMinorPopups();
	void DrawBanner();
	/** The first races: one short line at a time, when it applies, until the player has done it once. */
	void DrawHints(AApexVehicle* V, EApexRacePhase Phase);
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
		TexPos1, TexPos2, TexPos3, TexPos4, TexPos5, TexPos6, TexPos7, TexPos8, TexPosBlank,
		TexLapFrame,
		TexCount3, TexCount2, TexCount1, TexCountGo,
		TexNum
	};
	bool HasTex(int32 Id) const;
	/** Kit texture size in screen pixels at Scale (kit pixels * 0.5 * S * Scale). */
	FVector2D TexSize(int32 Id, float Scale = 1.f) const;
	void DrawTexCentered(int32 Id, const FVector2D& Center, float Scale, const FLinearColor& Tint, float RotDeg = 0.f);
	/** Draw a sub-rectangle of a texture (UV0..UV1) into a screen rectangle. */
	void DrawTexRect(int32 Id, float X, float Y, float RW, float RH, const FVector2D& UV0, const FVector2D& UV1, const FLinearColor& Tint);

	FVector2D MeasureText(const FText& Text, int32 Font) const;
	void DrawTextAt(const FText& Text, int32 Font, float X, float Y, const FLinearColor& Color, float AlignX = 0.f, float AlignY = 0.f, float Scale = 1.f, bool bShadow = true);
	/** Allocation-free ASCII drawing with tabular digits (for numbers that change every frame). Returns width. */
	float DrawAscii(const TCHAR* Str, int32 Font, float X, float Y, const FLinearColor& Color, float AlignX = 0.f, float AlignY = 0.f, float Scale = 1.f, bool bShadow = true);
	float MeasureAscii(const TCHAR* Str, int32 Font, float Scale = 1.f) const;
	void AddTextRun(const FString& Text, const FApexHudFont& F, float X, float Y, const FVector2D& Size, const FLinearColor& Color, float Scale, bool bShadow);

	// --- Overlays ---
	void UpdateOnlinePanel(const FApexOnline& Net, EApexRacePhase Phase, bool bHome);
	void DrawOnlineStatus(const FApexOnline& Net);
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
	void OnNextRacePressed();
	void OpenSettings();
	void CloseSettings();

	/** Leaving goes through a cover: the next map's loading time shows it instead of a frozen race. */
	enum class ELeave : uint8 { None, Restart, Garage, NextRace };
	void BeginLeave(ELeave Where);
	void TickCover();
	void ShowCover(bool bAnimateIn, bool bTrack, const FText& Kicker, const FText& Title);
	FText GetPauseInfo() const;

	// --- Bindings ---
	TWeakObjectPtr<AApexVehicle> BoundVehicle;
	TWeakObjectPtr<AApexRaceGameMode> BoundGameMode;

	// --- Frame ---
	double Now = 0.0;           // UI clock (seconds): real time minus time spent paused
	double LastRealTime = 0.0;  // World real time at the previous DrawHUD
	float Dt = 0.f;
	float W = 1920.f;
	float H = 1080.f;
	// Pixels in the platform safe frame; zero on desktop. Keep projected world tags full-screen.
	float SafeLeft = 0.f, SafeRight = 0.f, SafeTop = 0.f, SafeBottom = 0.f;
	float S = 1.f;
	bool bFirstFrame = true;

	// --- Fonts / text ---
	FApexHudFont Fonts[FontNum];
	float FontScaleBuilt = -1.f;
	/** This frame's text, drawn over the canvas art by a Slate layer (see ApexHudText.h for why not FCanvas). */
	TSharedPtr<FApexHudTextList> TextList;
	TSharedPtr<SWidget> TextLayer;

	FApexHudStrings Str;

	// --- Batching ---
	TArray<FCanvasUVTri> TriBatch;

	// --- Kit textures (rooted by ApexUI::HudTexture; null = not imported, procedural fallback) ---
	UTexture2D* Kit[TexNum] = {};
	bool bKitLoaded = false;

	// --- Minimap ---
	TArray<FVector2D> MapPoints;      // world XY along the main spline
	TArray<TArray<FVector2D>> MapCuts; // and along each shortcut
	float SavedBestLap = 0.f;         // best lap in the save, read with the map
	TArray<FVector2D> MapScratch;     // per-frame transformed points (reused)
	bool bMapBuilt = false;
	double NextMapAttempt = 0.0;
	float MapZoom = 50000.f;
	FLinearColor MapColor = FLinearColor(0.f, 0.88f, 1.f);

	// --- Rival tags ---
	struct FRivalTag
	{
		TWeakObjectPtr<AApexVehicle> Car;
		FVector2D At = FVector2D::ZeroVector;
		float Alpha = 0.f;
		float Dist = 0.f;
		double NextTrace = 0.0;
		int32 Position = 0;
		bool bInSight = false;
		bool bWant = false;
		bool bTarget = false;
		bool bGrudge = false;   // the one who took us out
		float Stagger = 0.f;    // off balance: the next hit may do it
	};
	FRivalTag Tags[12];
	float BehindAlpha = 0.f;
	float BehindX = 0.f;
	float BehindGap = 0.f;
	int32 BehindPos = 0;

	// --- First-race hints ---
	enum EHint : int32 { HintStart, HintDrift, HintNitro, HintPerfect, HintShock, HintTakedown, HintRoll, HintNum };
	int32 HintNow = -1;
	float HintAge = 0.f;
	float HintDoneAge = -1.f;
	float HintGap = 0.f;
	int32 HintLast = -1;            // the one before: not again until a while later
	uint32 Learnt = 0;
	uint8 HintShown[HintNum] = {};
	bool bHintPad = false;
	FText VictimName;

	// --- Popups (fixed arrays; no allocation when events fire) ---
	static constexpr int32 MaxPopups = 4;
	FApexHudPopup Popups[MaxPopups];   // [0] is on screen, the rest wait in order
	int32 NumPopups = 0;
	static constexpr int32 MaxMinor = 2;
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
	EApexNitroTier LastTier = EApexNitroTier::Off;
	double ShockTime = -100.0;
	double TakedownFlashTime = -100.0;
	double PerfectFlashTime = -100.0;
	int32 LastNitroLevel = 0;         // charged thirds of the bar (0..3)
	double NitroLevelTime = -100.0;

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
	TSharedPtr<SWidget> OnlineOverlay;
	bool bWaitingForGrid = false;
	FText OnlineLabel;
	double RefreshOnlineAt = -1.0;
	TSharedPtr<SApexPauseMenu> PauseMenu;
	TSharedPtr<SApexResultsScreen> ResultsScreen;
	TSharedPtr<SApexMenuRoot> SettingsScreen;   // over the pause menu
	TSharedPtr<SApexLoadingCover> Cover;
	bool bCovered = false;
	int32 CoverFrames = 0;
	double CoverSince = 0.0;                    // real seconds
	ELeave Leaving = ELeave::None;
	bool bWasActive = false;
	bool bPauseOpen = false;
	bool bResultsOpen = false;
	bool bLeaving = false;
	double NextResultsRefresh = 0.0;
	uint32 ResultsHash = 0;
	int32 ResultsCreditsShown = -1;
};
