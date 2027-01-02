// NEON APEX — Slate menus built in C++ (system 5: UI).
//
//  SApexMenuRoot      : the front-end stack, Title -> Main -> Garage -> TrackSelect -> Settings.
//  SApexPauseMenu     : in-race pause overlay (Resume / Restart / Settings / Quit).
//  SApexResultsScreen : post-race standings, stats and credits (Race again / Garage / Next race).
//
// Every screen works with keyboard (arrows/WASD, Enter, Esc), gamepad (D-pad / left stick, A, B, Start)
// and mouse (hover selects, click activates). The root widget keeps keyboard focus and routes input to
// the active screen; buttons are non-focusable so a mouse click never steals focus from it.
#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Input/Reply.h"
#include "Input/NavigationReply.h"
#include "ApexTypes.h"

class UApexGameInstance;
class FApexOnline;
class SWidgetSwitcher;
class STextBlock;
class SVerticalBox;
class SApexMenuScreen;
class SApexHintBar;
class SApexLoadingCover;
class SApexTrackPicture;
class SBox;

enum class EApexMenuScreen : uint8
{
	Title,
	Main,
	Garage,
	TrackSelect,
	Settings,
	Online,
	Campaign,
	Count
};

/** Abstract navigation intent produced from keys / gamepad / stick navigation. */
enum class EApexNav : uint8
{
	None,
	Up,
	Down,
	Left,
	Right,
	Confirm,
	Back,
	Start,
};

/** Fired when the garage wants the turntable to show a car (index into ApexCatalog::GetCars) in a paint. */
DECLARE_DELEGATE_TwoParams(FOnApexGaragePreview, int32 /*CarIndex*/, const FLinearColor& /*Paint*/);
DECLARE_DELEGATE_OneParam(FOnApexMenuScreenChanged, EApexMenuScreen /*NewScreen*/);

namespace ApexMenu
{
	/** Race overlays for online play never pause simulation or offer a restart. */
	TSharedRef<SWidget> OnlinePanel(const FText& Title, TAttribute<FText> Detail, const FText& Action, FSimpleDelegate Leave, FSimpleDelegate Resume = FSimpleDelegate(), FSimpleDelegate Reset = FSimpleDelegate());

	TSharedRef<SWidget> OnlineResults(const FApexOnline& Net, FSimpleDelegate Leave);

	/** Key -> navigation intent (keyboard + gamepad buttons; the left stick arrives as OnNavigation). */
	NEONAPEX_API EApexNav NavFromKey(const FKey& Key);
	/** Slate navigation event (stick / unhandled arrows) -> intent. */
	NEONAPEX_API EApexNav NavFromNavigationEvent(const FNavigationEvent& Event);
	/** Test hook (-ApexFlowTest): sends a key press or release through Slate as if user 0 had pressed it, so it takes
	 *  the same route as a real keyboard / gamepad (focused widget, or the game viewport and Enhanced Input). */
	NEONAPEX_API void InjectKey(const FKey& Key, bool bDown);
	/** Call when a screen comes up: the pointer selects nothing until it moves. False: the next hover counts whatever it did. */
	void PointerRests(bool bRests = true);
	bool PointerMoved();
	/** What the player uses right now, for the key hints. */
	void NotePad(bool bPad);
	NEONAPEX_API const TCHAR* ScreenName(EApexMenuScreen Screen);
	/** Front-end screen that is up now (Count outside the menu map), for test scripts. */
	NEONAPEX_API EApexMenuScreen ActiveScreen();
}

// -------------------------------------------------------------------------------------------------
// Front-end root
// -------------------------------------------------------------------------------------------------
class NEONAPEX_API SApexMenuRoot : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexMenuRoot)
		: _InitialScreen(EApexMenuScreen::Title)
	{}
		SLATE_ARGUMENT(TWeakObjectPtr<UApexGameInstance>, GameInstance)
		/** Any UObject in the menu world (used for UI sounds and quitting). */
		SLATE_ARGUMENT(TWeakObjectPtr<UObject>, WorldContext)
		SLATE_ARGUMENT(EApexMenuScreen, InitialScreen)
		SLATE_EVENT(FOnApexGaragePreview, OnGaragePreview)
		SLATE_EVENT(FOnApexMenuScreenChanged, OnScreenChanged)
		SLATE_EVENT(FSimpleDelegate, OnQuitGame)
		/** Bound: the root shows only its initial screen over something else (settings over a paused race) and calls
		 *  this when the player leaves it. */
		SLATE_EVENT(FSimpleDelegate, OnClose)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SApexMenuRoot();

	// SWidget
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnTouchStarted(const FGeometry& MyGeometry, const FPointerEvent& TouchEvent) override;
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

	// Navigation between screens
	void GoTo(EApexMenuScreen Screen);
	void GoBack();
	/** Another track was picked on the track screen: its pictures fill the background. */
	void ShowTrackPicture(FName TrackId);
	/** Fades the menu out behind the loading cover of the selected track, then saves the race setup and loads the race. */
	void BeginRaceLaunch();
	bool IsLaunching() const { return LaunchT >= 0.f; }
	EApexMenuScreen GetScreen() const { return Current; }
	EApexMenuScreen GetPreviousScreen() const { return Previous; }

	// Services for the screens
	UApexGameInstance* GetGameInstance() const;
	UObject* GetWorldContext() const { return WorldContext.Get(); }
	double GetTime() const { return Time; }
	/** 0..1 eased progress of the current screen's entrance animation. */
	float GetTransition01() const;
	void PreviewCar(int32 CarIndex, const FLinearColor& Paint);
	/** Turntable back to the car + paint saved in the game instance. */
	void PreviewSelectedCar();
	void RequestQuit();
	/** Feed one navigation intent to the active screen as if a key was pressed (test hooks, e.g. -ApexGarageCycle). */
	bool SimulateNav(EApexNav Nav) { return RouteNav(Nav); }
	void PlayMoveSound() const;
	void PlayConfirmSound() const;
	void PlayBackSound() const;
	void PlayErrorSound() const;

private:
	bool RouteNav(EApexNav Nav);
	void RefreshHints();
	/** Stops drawing the 3D view while a picture covers all of it. */
	void SetWorldHidden(bool bHidden);

	TWeakObjectPtr<UApexGameInstance> GameInstance;
	TWeakObjectPtr<UObject> WorldContext;
	FOnApexGaragePreview OnGaragePreview;
	FOnApexMenuScreenChanged OnScreenChanged;
	FSimpleDelegate OnQuitGame;
	FSimpleDelegate OnClose;
	bool bOverlay = false;
	bool bWorldHidden = false;

	TSharedPtr<SApexTrackPicture> TrackPicture;
	float TrackPictureT = 0.f;
	TSharedPtr<SApexHintBar> HintBar;
	TSharedPtr<SBox> CoverSlot;
	TSharedPtr<SApexLoadingCover> Cover;
	int32 OpenFrames = 0;           // frames since the menu map opened, under its first cover
	TSharedPtr<SWidgetSwitcher> Switcher;
	TArray<TSharedPtr<SApexMenuScreen>> Screens;
	EApexMenuScreen Current = EApexMenuScreen::Title;
	EApexMenuScreen Previous = EApexMenuScreen::Title;

	double Time = 0.0;
	float TransitionT = 1.f;
	/** +1: the new screen slides in from the right (forward), -1: from the left (back). */
	float TransitionDir = 1.f;
	float FocusCheckTimer = 0.f;

	/** Race launch: -1 idle, else seconds since BeginRaceLaunch. */
	float LaunchT = -1.f;
	bool bLaunchFired = false;

	// Credits chip: the number rolls to the new balance and flashes; a delta tag shows what changed.
	int32 CachedCredits = -1;
	float ShownCredits = -1.f;
	int32 ShownCreditsInt = -1;
	float CreditFlashT = 0.f;
	int32 CreditDelta = 0;
	FText CreditsText;
	FText CreditDeltaText;
};

// -------------------------------------------------------------------------------------------------
// Pause menu
// -------------------------------------------------------------------------------------------------
class NEONAPEX_API SApexPauseMenu : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexPauseMenu) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UObject>, WorldContext)
		SLATE_EVENT(FSimpleDelegate, OnResume)
		SLATE_EVENT(FSimpleDelegate, OnResetCar)
		SLATE_EVENT(FSimpleDelegate, OnRestart)
		SLATE_EVENT(FSimpleDelegate, OnSettings)
		SLATE_EVENT(FSimpleDelegate, OnQuit)
	SLATE_END_ARGS()

	static constexpr int32 ItemRestart = PLATFORM_IOS ? 2 : 1;
	static constexpr int32 ItemSettings = ItemRestart + 1;
	static constexpr int32 ItemQuit = ItemSettings + 1;
	static constexpr int32 NumItems = ItemQuit + 1;

	void Construct(const FArguments& InArgs);
	/** Entrance animation restarted (call each time it is shown). InInfo: where the race stands ("NEON HARBOR  ·  LAP 2/3"). */
	void ResetForShow(const FText& InInfo, int32 InSelected = 0);

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	bool HandleNav(EApexNav Nav);
	void Activate(int32 Index);
	void SetSelected(int32 Index);
	TSharedRef<SWidget> MakeItem(int32 Index, const FText& Label, const FText& Sub);

	TWeakObjectPtr<UObject> WorldContext;
	FSimpleDelegate OnResume;
	FSimpleDelegate OnResetCar;
	FSimpleDelegate OnRestart;
	FSimpleDelegate OnQuit;
	FSimpleDelegate OnSettings;
	FText Info;
	int32 Selected = 0;
	double Time = 0.0;
	float Appear = 0.f;
	float FocusCheckTimer = 0.f;
	float ItemOffset[NumItems] = {};
	TSharedPtr<SWidget> Panel;
};

// -------------------------------------------------------------------------------------------------
// Results screen
// -------------------------------------------------------------------------------------------------
/** One line of the results table (built by the HUD from AApexRaceGameState::Standings). */
struct FApexResultRow
{
	int32 Position = 0;
	FText Name;
	bool bPlayer = false;
	bool bFinished = false;
	float FinishTime = 0.f;
	float BestLap = 0.f;
	int32 Takedowns = 0;
	int32 Score = 0;
	FLinearColor Color = FLinearColor::White;
};

class NEONAPEX_API SApexResultsScreen : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexResultsScreen)
		: _TotalCredits(0)
	{}
		SLATE_ARGUMENT(TWeakObjectPtr<UObject>, WorldContext)
		SLATE_ARGUMENT(FText, TrackName)
		SLATE_ARGUMENT(FApexRaceResult, Result)
		SLATE_ARGUMENT(int32, TotalCredits)
		SLATE_ARGUMENT(TArray<FApexResultRow>, Rows)
		SLATE_EVENT(FSimpleDelegate, OnRestart)
		SLATE_EVENT(FSimpleDelegate, OnGarage)
		SLATE_EVENT(FSimpleDelegate, OnNextRace)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Rebuild the standings table (AI cars keep finishing while results are up). */
	void SetRows(const TArray<FApexResultRow>& Rows);
	/** Update the player's result (e.g. once the game mode has submitted it) and the bank balance. */
	void SetResult(const FApexRaceResult& Result, int32 TotalCredits);

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	bool HandleNav(EApexNav Nav);
	void Activate(int32 Index);
	void SetSelected(int32 Index);
	void RefreshResultTexts();
	TSharedRef<SWidget> MakeButton(int32 Index, const FText& Label);
	TSharedRef<SWidget> MakeStatLine(TAttribute<FText> Label, TAttribute<FText> Value, const FLinearColor& Color);

	TWeakObjectPtr<UObject> WorldContext;
	FSimpleDelegate OnRestart;
	FSimpleDelegate OnGarage;
	FSimpleDelegate OnNextRace;
	FApexRaceResult Result;
	int32 TotalCredits = 0;
	FText TrackName;

	TSharedPtr<SVerticalBox> RowsBox;
	int32 Selected = 0;
	double Time = 0.0;
	float Appear = 0.f;
	float FocusCheckTimer = 0.f;
	float CountUpT = 0.f;
	int32 ShownCredits = -1;

	// Cached display texts (rebuilt on change only).
	FText HeadlineText;
	FText SubText;
	FText ScoreText;
	FText TakedownsText;
	FText NearMissText;
	FText StuntsText;
	FText BestLapText;
	FText TotalTimeText;
	FText EarnedText;
	FText BankText;
	FText DriftText;
	FText AirText;
	FText OvertakesText;
	FText BreakdownText;
	FLinearColor HeadlineColor = FLinearColor::White;

	// Driver XP strip: the XP total rolls from before to after the race alongside the credits, so the bar fills and
	// wraps at each level-up.
	int32 XPBefore = 0;
	int32 XPEarned = 0;
	int32 ShownLevel = 0;
	float LevelFlashT = 0.f;
	float XPShown01 = 0.f;
	FText LevelText;
	FText XPText;
	bool bNewBestLap = false;
};
