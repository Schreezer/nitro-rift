#include "ApexVideo.h"
#include "ApexTypes.h"
#include "ApexMacWindow.h"
#include "ApexThreads.h"
#include "ApexUpscaler.h"
#include "ApexEnvironment.h"
#include "UObject/UObjectIterator.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Components/MeshComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "RHI.h"
#include "RHIStats.h"
#include "Scalability.h"
#include "UnrealClient.h"

namespace
{
	const TCHAR* GSection = TEXT("ApexVideo");
	const TCHAR* GFullscreenKey = TEXT("Fullscreen");
	constexpr int32 GVideoVersion = 3;
	constexpr int32 GDefaultQuality = PLATFORM_IOS ? 1 : 2;   // iOS starts at the mobile Medium candidate; desktop High

	TAutoConsoleVariable<float> CVarMotionBlur(TEXT("apex.Video.MotionBlur"), 0.f,
		TEXT("Player motion blur, 0 (off, default) to 1. Even at 1 it is a short shutter; the frame's outer edge blur is separate."));
	TAutoConsoleVariable<int32> CVarDynamicRes(TEXT("apex.Video.DynamicRes"), 1,
		TEXT("1: the 3D view drops toward the video mode's floor before the GPU misses 60 fps, in one step of the right size, and climbs back. 0 pins it."));
	TAutoConsoleVariable<int32> CVarEvenFrames(TEXT("apex.Video.EvenFrames"), 1,
		TEXT("1: at a capped 60, every picture stays on screen for a full 1/60 s (two refreshes of a 120 Hz panel, never one or three). 0: shown the moment it is done."));
	TAutoConsoleVariable<int32> CVarHeadroom(TEXT("apex.Video.Headroom"), 1,
		TEXT("1: Sharp shades up to 1300 lines instead of 1040 while the GPU has proven room for them. 0: 1040 is the most."));
	TAutoConsoleVariable<int32> CVarDynamicResLog(TEXT("apex.Video.DynamicRes.Log"), 0, TEXT("1: log every change of the dynamic 3D resolution."));

	/**
	 * Races lit by Lumen hang the GPU within minutes on an M1 Max with macOS 27.2: 11 of 16 long harbor races ended that way,
	 * at 1280x720 and at 2992x1870, with MetalFX and with TSR, and the engine cannot go on after it. None of the races with
	 * the fast lighting did. The cause is somewhere in the engine's geometry work and not known yet, so Epic uses the fast
	 * lighting too. apex.World.FullGI 1, by hand or on the command line, still turns Lumen on.
	 */
	TAutoConsoleVariable<int32> CVarAllowLumen(TEXT("apex.Video.AllowLumen"), 0, TEXT("1: the Epic preset lights the race with Lumen (GPU hangs, see ApexVideo.cpp). 0: every preset uses the fast lighting."));

	EApexVideoMode GMode = PLATFORM_IOS ? EApexVideoMode::Performance : EApexVideoMode::Sharp;
	int32 GQuality = GDefaultQuality;
	TWeakObjectPtr<UApexVideoSubsystem> GSubsystem;

	void SetCVar(const TCHAR* Name, float Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (!FMath::IsNearlyEqual(Var->GetFloat(), Value, 0.01f))
			{
				Var->Set(Value, ECVF_SetByGameSetting);
			}
		}
	}

	/** -windowed / -ResX test runs bring their own window. */
	bool HasCommandLineWindow()
	{
		const TCHAR* Cmd = FCommandLine::Get();
		return FCString::Stristr(Cmd, TEXT("ResX=")) != nullptr || FParse::Param(Cmd, TEXT("windowed"));
	}

	/**
	 * The engine ends the program when one of its own Metal command buffers fails; nothing in game code can carry on from
	 * there. What we can do is start the next session on the plain path: the marker is written while going down, read once.
	 */
	FString GpuCrashMarker()
	{
		return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ApexGpuCrash.txt"));
	}

	bool GSafeSession = false;   // no MetalFX, at most 1440 lines out

	/** Watches for MetalRHI's failure report. The engine goes down inside that report, sometimes before any error text exists. */
	class FMetalFailureWatch final : public FOutputDevice
	{
	public:
		virtual bool CanBeUsedOnMultipleThreads() const override { return true; }   // called at once, on the reporting thread
		virtual bool CanBeUsedOnPanicThread() const override { return true; }
		virtual void Serialize(const TCHAR* Text, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			static const FName Metal(TEXT("LogMetal"));
			if (Category == Metal && FCString::Stristr(Text, TEXT("Command Buffer Failure")))
			{
				FFileHelper::SaveStringToFile(TEXT("a Metal command buffer failed\n"), *GpuCrashMarker());
			}
		}
	};
	FMetalFailureWatch GMetalFailureWatch;

	FAutoConsoleCommand GTestGpuReport(TEXT("apex.Video.TestGpuReport"), TEXT("Diagnostic: logs a line like MetalRHI's failure report, so that the next launch takes the safe path."),
		FConsoleCommandDelegate::CreateLambda([] { GLog->Log(FName(TEXT("LogMetal")), ELogVerbosity::Warning, TEXT("Metal Command Buffer Failure: none, a test")); }));

	/**
	 * -ApexVideoCycle=<file>: in a running race (any driver), switches console variables every so many frames and takes the last
	 * frames of each stretch as screenshots: the player's own camera, at speed, with and without a setting. For tests.
	 *   @start <s>   seconds after the race map opens (default 14)      @hold <frames> (30)      @shots <n> consecutive (1)      @rounds <n> (1)
	 *   <name> | <cvar> <value>; <cvar> <value>; ...      "mat:<Parameter> <value>" sets a scalar on every material of the player's car (stays set)
	 * Shots are <-ApexShotPrefix>_<round>_<name>_<n>.png. Quits at the end. Use with -UseFixedTimeStep -FPS=60.
	 */
	struct FCycle
	{
		struct FVariant { FString Name; TArray<TPair<FString, FString>> Set; };
		TArray<FVariant> Variants;
		TArray<TPair<IConsoleVariable*, FString>> Undo;
		FString Prefix = TEXT("cycle");
		float Start = 14.f;
		int32 Hold = 30, Shots = 1, Rounds = 1, At = 0, Round = 0, Frame = -1;

		bool Load(const FString& File)
		{
			TArray<FString> Lines;
			FFileHelper::LoadFileToStringArray(Lines, *File);
			FParse::Value(FCommandLine::Get(), TEXT("ApexShotPrefix="), Prefix);
			for (const FString& Line : Lines)
			{
				TArray<FString> W;
				Line.ParseIntoArrayWS(W);
				if (W.Num() == 0 || W[0].StartsWith(TEXT("#"))) { continue; }
				if (W[0] == TEXT("@start")) { Start = FCString::Atof(*W[1]); continue; }
				if (W[0] == TEXT("@hold")) { Hold = FCString::Atoi(*W[1]); continue; }
				if (W[0] == TEXT("@shots")) { Shots = FCString::Atoi(*W[1]); continue; }
				if (W[0] == TEXT("@rounds")) { Rounds = FCString::Atoi(*W[1]); continue; }
				FVariant V;
				FString Rest;
				if (!Line.Split(TEXT("|"), &V.Name, &Rest)) { V.Name = Line; }
				V.Name.TrimStartAndEndInline();
				TArray<FString> Parts;
				Rest.ParseIntoArray(Parts, TEXT(";"));
				for (const FString& P : Parts)
				{
					W.Reset();
					P.ParseIntoArrayWS(W);
					if (W.Num() == 2) { V.Set.Add({ W[0], W[1] }); }
				}
				Variants.Add(V);
			}
			return Variants.Num() > 0;
		}

		void Tick(UWorld* World)
		{
			if (Variants.Num() == 0 || !World || !World->GetMapName().Contains(TEXT("Race")) || World->GetTimeSeconds() < Start) { return; }
			if (Frame < 0 || ++Frame >= Hold)
			{
				for (int32 i = Undo.Num() - 1; i >= 0; --i) { Undo[i].Key->Set(*Undo[i].Value, ECVF_SetByConsole); }
				Undo.Reset();
				if (Frame >= 0 && ++At >= Variants.Num())
				{
					At = 0;
					if (++Round >= Rounds)
					{
						Variants.Reset();
						UE_LOG(LogApex, Display, TEXT("ApexVideoCycle: done"));
						GEngine->DeferredCommands.Add(TEXT("quit"));
						return;
					}
				}
				Frame = 0;
				for (const TPair<FString, FString>& S : Variants[At].Set)
				{
					if (S.Key.StartsWith(TEXT("mat:")))
					{
						const APawn* Car = World->GetFirstPlayerController() ? World->GetFirstPlayerController()->GetPawn() : nullptr;
						TInlineComponentArray<UMeshComponent*> Meshes(Car);
						for (UMeshComponent* M : Meshes)
						{
							for (int32 i = 0; i < M->GetNumMaterials(); ++i)
							{
								if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(M->GetMaterial(i))) { MID->SetScalarParameterValue(FName(*S.Key.RightChop(4)), FCString::Atof(*S.Value)); }
							}
						}
					}
					else if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*S.Key))
					{
						Undo.Add({ Var, Var->GetString() });
						Var->Set(*S.Value, ECVF_SetByConsole);
					}
					else { UE_LOG(LogApex, Warning, TEXT("ApexVideoCycle: no variable %s"), *S.Key); }
				}
			}
			const int32 Shot = Frame - (Hold - Shots);
			if (Shot >= 0)
			{
				FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s_%d_%s_%d.png"), *Prefix, Round, *Variants[At].Name, Shot), true, false);
			}
		}
	};
	FCycle GCycle;

	void SaveInt(const TCHAR* Key, int32 Value)
	{
		if (GConfig)
		{
			GConfig->SetInt(GSection, Key, Value, GGameUserSettingsIni);
			GConfig->Flush(false, GGameUserSettingsIni);
		}
	}
}

/**
 * Saves the engine's settings so that the next launch opens a window, whatever is on screen now. Full screen is our own
 * setting ([ApexVideo] Fullscreen) and is entered after the first frames (UApexVideoSubsystem::Tick): the engine opens the
 * game window before any game code exists, and waits for macOS inside that call without a way out, so a refused full-screen
 * request at launch was a black, dead program.
 */
static void SaveForWindowedStart(UGameUserSettings* Settings)
{
#if PLATFORM_IOS
	Settings->SaveSettings();
	return;
#else
	const EWindowMode::Type Mode = Settings->GetFullscreenMode();
	Settings->SetFullscreenMode(EWindowMode::Windowed);
	Settings->SaveSettings();
	Settings->SetFullscreenMode(Mode);
#endif
}

static FAutoConsoleCommand GVideoSetCommand(TEXT("apex.Video.Set"),
	TEXT("apex.Video.Set <mode 0-3> <quality 0-3> <fullscreen 0|1>: what the settings menu does, for tests (saves the choice). -1 skips one."),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
	{
		auto Arg = [&Args](int32 i) { return Args.IsValidIndex(i) ? FCString::Atoi(*Args[i]) : -1; };
		if (Arg(0) >= 0) { ApexVideo::SetMode(EApexVideoMode(Arg(0))); }
		if (Arg(1) >= 0) { ApexVideo::SetQuality(Arg(1)); }
		if (Arg(2) >= 0) { ApexVideo::SetFullscreen(Arg(2) != 0); }
		FIntPoint R, O;
		ApexVideo::CurrentSizes(R, O);
		auto Get = [](const TCHAR* Name) { const IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name); return V ? V->GetInt() : -1; };
		UE_LOG(LogApex, Display, TEXT("ApexVideo: set mode %d quality %d: 3D %dx%d -> %dx%d, anisotropy %d, pool %d, gather %d, sg.Shadow %d"), int32(GMode), GQuality, R.X, R.Y, O.X, O.Y,
			Get(TEXT("r.MaxAnisotropy")), Get(TEXT("r.Streaming.PoolSize")), Get(TEXT("r.Lumen.FinalGatherMethod")), Get(TEXT("sg.ShadowQuality")));
	}));

const ApexVideo::FModeSpec& ApexVideo::Spec(EApexVideoMode Mode)
{
	static const FModeSpec Specs[int32(EApexVideoMode::Num)] = {
		{ 1440,  800,  720,  800 },   // Performance
		{    0,  900,  800,  900 },   // Balanced
		{    0, 1040,  880, 1300 },   // Sharp (default)
		{    0, 1400, 1100, 1400 },   // Ultra
	};
	return Specs[FMath::Clamp(int32(Mode), 0, int32(EApexVideoMode::Num) - 1)];
}

float ApexVideo::MotionBlur()
{
	return FMath::Clamp(CVarMotionBlur.GetValueOnGameThread(), 0.f, 1.f);
}

void ApexVideo::SetMotionBlur(float Amount)
{
	CVarMotionBlur->Set(FMath::Clamp(Amount, 0.f, 1.f), ECVF_SetByGameSetting);
	SaveInt(TEXT("MotionBlur"), FMath::RoundToInt(FMath::Clamp(Amount, 0.f, 1.f) * 100.f));
}

EApexVideoMode ApexVideo::GetMode()
{
	return GMode;
}

void ApexVideo::SetMode(EApexVideoMode Mode)
{
#if PLATFORM_IOS
	return; // mobile device profile, no desktop trial mode
#else
	GMode = EApexVideoMode(FMath::Clamp(int32(Mode), 0, int32(EApexVideoMode::Num) - 1));
	SaveInt(TEXT("Mode"), int32(GMode));
	if (UApexVideoSubsystem* Sub = GSubsystem.Get())
	{
		Sub->Apply();
	}
#endif
}

int32 ApexVideo::GetQuality()
{
	return GQuality;
}

void ApexVideo::SetQuality(int32 Level)
{
	GQuality = FMath::Clamp(Level, 0, 3);
	SaveInt(TEXT("Quality"), GQuality);
	if (UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr)
	{
		Settings->SetOverallScalabilityLevel(GQuality);
		if (GQuality == 2 && !PLATFORM_IOS)
		{
			Settings->SetTextureQuality(3);   // the shipping High preset keeps Epic textures: 32 GB of unified memory
		}
		if (PLATFORM_IOS) { Settings->ApplyNonResolutionSettings(); }
		else { Settings->ApplySettings(false); }
		SaveForWindowedStart(Settings);
	}
	if (UApexVideoSubsystem* Sub = GSubsystem.Get())
	{
		Sub->Apply();
	}
	// Fast lighting or Lumen goes with the preset.
	for (TObjectIterator<AApexEnvironment> It; It; ++It)
	{
		if (It->GetWorld() && It->GetWorld()->IsGameWorld())
		{
			It->ApplyLightingPath();
		}
	}
}

void ApexVideo::SetFullscreen(bool bOn)
{
#if PLATFORM_IOS
	return; // UIKit owns the surface; never request a desktop window size.
#else
	UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!Settings)
	{
		return;
	}
	const FIntPoint Desktop = Settings->GetDesktopResolution();   // real pixels: game windows are high-DPI
	Settings->SetFullscreenMode(bOn ? EWindowMode::WindowedFullscreen : EWindowMode::Windowed);
	if (bOn)
	{
		Settings->SetScreenResolution(Desktop);
	}
	else
	{
		// Three quarters of the desktop, 16:9.
		const int32 WinH = FMath::Max(540, FMath::Min(Desktop.Y * 3 / 4, Desktop.X * 3 / 4 * 9 / 16)) & ~1;
		Settings->SetScreenResolution(FIntPoint((WinH * 16 / 9) & ~1, WinH));
	}
	Settings->ApplySettings(false);
	Settings->ConfirmVideoMode();
	SaveInt(GFullscreenKey, bOn ? 1 : 0);
	SaveForWindowedStart(Settings);
#endif
}

bool ApexVideo::IsFrameRateCapped()
{
	const UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	return !Settings || Settings->GetFrameRateLimit() > 0.f;
}

void ApexVideo::SetFrameRateCapped(bool bCapped)
{
#if PLATFORM_IOS
	bCapped = true; // leave higher refresh and thermal tuning to a measured device pass
#endif
	if (UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr)
	{
		Settings->SetVSyncEnabled(true);
		Settings->SetFrameRateLimit(bCapped ? 60.f : 0.f);
		Settings->ApplyNonResolutionSettings();
		SaveForWindowedStart(Settings);
	}
}

FIntPoint ApexVideo::ViewportSize()
{
	const FViewport* VP = GEngine && GEngine->GameViewport ? GEngine->GameViewport->Viewport : nullptr;
	return VP ? VP->GetSizeXY() : FIntPoint(0, 0);
}

void ApexVideo::CurrentSizes(FIntPoint& OutRender, FIntPoint& OutOutput)
{
	const FIntPoint Size = ViewportSize();
	const IConsoleVariable* Primary = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
	const IConsoleVariable* Secondary = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SecondaryScreenPercentage.GameViewport"));
	const float P = Primary && Primary->GetFloat() > 0.f ? Primary->GetFloat() / 100.f : 1.f;
	const float O = Secondary && Secondary->GetFloat() > 0.f ? Secondary->GetFloat() / 100.f : 1.f;
	OutOutput = FIntPoint(FMath::RoundToInt(Size.X * O), FMath::RoundToInt(Size.Y * O));
	OutRender = FIntPoint(FMath::RoundToInt(Size.X * O * P), FMath::RoundToInt(Size.Y * O * P));
}

// =================================================================================================
// UApexVideoSubsystem
// =================================================================================================

ETickableTickType UApexVideoSubsystem::GetTickableTickType() const
{
	return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Conditional;
}

TStatId UApexVideoSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UApexVideoSubsystem, STATGROUP_Tickables);
}

void UApexVideoSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	GSubsystem = this;
	if (IsRunningCommandlet() || !FApp::CanEverRender())
	{
		return;
	}
	ApexMacWindow::InstallFullScreenGuard();
	ApexThreads::Startup();
	if (!HasCommandLineWindow())   // scripted runs neither leave the marker nor use it up
	{
		GLog->AddOutputDevice(&GMetalFailureWatch);
		if (IFileManager::Get().FileExists(*GpuCrashMarker()))
		{
			IFileManager::Get().Delete(*GpuCrashMarker());
			GSafeSession = true;
			if (IConsoleVariable* MetalFX = IConsoleManager::Get().FindConsoleVariable(TEXT("apex.Video.MetalFX")))   // Mac only
			{
				MetalFX->Set(0, ECVF_SetByGameSetting);
			}
			UE_LOG(LogApex, Warning, TEXT("ApexVideo: the last session ended in a Metal error: this one runs without MetalFX"));
		}
	}
	// Scripted runs with their own window (-windowed -ResX=.. -Apex..) must not leave it in the player's settings.
	if (HasCommandLineWindow() && !GIsEditor && FCString::Stristr(FCommandLine::Get(), TEXT("-Apex")) && !FCString::Stristr(FCommandLine::Get(), TEXT("GameUserSettingsINI=")))
	{
		if (FConfigFile* File = GConfig->FindConfigFile(GGameUserSettingsIni))
		{
			File->NoSave = true;
		}
	}
	Migrate();
	int32 Wanted = 1;
	GConfig->GetInt(GSection, GFullscreenKey, Wanted, GGameUserSettingsIni);
	bEnterFullscreen = !PLATFORM_IOS && Wanted != 0 && !GIsEditor && !HasCommandLineWindow();
	const TCHAR* Cmd = FCommandLine::Get();
	const bool bCapped = FParse::Param(Cmd, TEXT("ApexPerfCapped"));
	if (bCapped || FParse::Param(Cmd, TEXT("ApexPerfLog")) || FCString::Stristr(Cmd, TEXT("ApexPerfAB=")))
	{
		// Measuring runs go as fast as they can, or with -ApexPerfCapped the way the game ships (vsync, 60), whatever the settings
		// file says. Console priority, so nothing is saved.
		IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync"))->Set(bCapped ? 1 : 0, ECVF_SetByConsole);
		IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"))->Set(bCapped ? 60 : 0, ECVF_SetByConsole);
	}
	FParse::Value(Cmd, TEXT("ApexVideoCsv="), CsvPath);
	FString CycleFile;
	if (FParse::Value(Cmd, TEXT("ApexVideoCycle="), CycleFile) && !GCycle.Load(CycleFile))
	{
		UE_LOG(LogApex, Warning, TEXT("ApexVideoCycle: nothing in %s"), *CycleFile);
	}
	FParse::Value(Cmd, TEXT("ApexVideoToggle="), ToggleName);
	bPresentAB = FParse::Param(Cmd, TEXT("ApexPresentAB"));
	bPresentLog = bPresentAB || FParse::Param(Cmd, TEXT("ApexPresentLog"));
	if (bPresentLog)
	{
		ApexMacWindow::InstallPresentLog();
	}
	int32 Value = 0;
	if (GConfig->GetInt(GSection, TEXT("Mode"), Value, GGameUserSettingsIni))
	{
		GMode = EApexVideoMode(FMath::Clamp(Value, 0, int32(EApexVideoMode::Num) - 1));
	}
	if (GConfig->GetInt(GSection, TEXT("Quality"), Value, GGameUserSettingsIni))
	{
		GQuality = FMath::Clamp(Value, 0, 3);
	}
	if (GConfig->GetInt(GSection, TEXT("MotionBlur"), Value, GGameUserSettingsIni))
	{
		CVarMotionBlur->Set(FMath::Clamp(float(Value) / 100.f, 0.f, 1.f), ECVF_SetByGameSetting);
	}
	// Test runs: -ApexVideoMode=0..3 without touching the saved choice.
	if (FParse::Value(FCommandLine::Get(), TEXT("ApexVideoMode="), Value))
	{
		GMode = EApexVideoMode(FMath::Clamp(Value, 0, int32(EApexVideoMode::Num) - 1));
	}
	if (CVarAllowLumen.GetValueOnGameThread() == 0)
	{
		IConsoleVariable* FullGI = IConsoleManager::Get().FindConsoleVariable(TEXT("apex.World.FullGI"));
		if (FullGI && FullGI->GetInt() < 0)
		{
			FullGI->Set(0, ECVF_SetByGameSetting);
		}
	}
	ApexUpscaler::Startup();
	// Before the first frame: scene targets never shrink (r.SceneRenderTargetResizeMethod 2), so a first frame at the
	// preset's 67% left every one of them 46% larger than the picture for the whole session.
	const UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	FIntPoint Size = Settings ? Settings->GetScreenResolution() : FIntPoint(0, 0);
	FParse::Value(FCommandLine::Get(), TEXT("ResX="), Size.X);
	FParse::Value(FCommandLine::Get(), TEXT("ResY="), Size.Y);
	if (Size.Y >= 16)
	{
		SetPercentages(Size);
	}
	bReady = true;
}

void UApexVideoSubsystem::Deinitialize()
{
	if (GLog)
	{
		GLog->RemoveOutputDevice(&GMetalFailureWatch);
	}
	if (bReady && !HasCommandLineWindow() && !GIsEditor)
	{
		if (UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr)
		{
			SaveForWindowedStart(Settings);   // the engine saves the mode by itself when the window's green button was used
		}
	}
	bReady = false;
	if (CsvRows.Num() > 0)
	{
		FFileHelper::SaveStringArrayToFile(CsvRows, *CsvPath);
		CsvRows.Reset();
	}
	Super::Deinitialize();
}

void UApexVideoSubsystem::Migrate()
{
#if PLATFORM_IOS
	return; // do not migrate iOS settings as if they came from a desktop display
#else
	UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!Settings || GIsEditor || HasCommandLineWindow())
	{
		return;   // a test run with its own window must not use up the player's one-time migration
	}
	int32 Version = 0;
	GConfig->GetInt(GSection, TEXT("Version"), Version, GGameUserSettingsIni);
	if (!Settings->IsVSyncEnabled())
	{
		// The menu has no switch for it, and FRAME RATE turns it on either way: a file without vsync was left by something else
		// (a measuring run, an old build). Whatever frame rate it holds is not a choice either.
		UE_LOG(LogApex, Display, TEXT("ApexVideo: the settings file (version %d) had vsync off and a %.0f fps limit: back to vsync and 60"), Version, Settings->GetFrameRateLimit());
		Settings->SetVSyncEnabled(true);
		Settings->SetFrameRateLimit(60.f);
		Settings->ApplyNonResolutionSettings();
		SaveForWindowedStart(Settings);
	}
	if (Version >= GVideoVersion)
	{
		return;
	}
	// Before version 1 the window was sized in desktop points and the 3D view was 67% of that: soft on any Retina
	// display. Give those files the new picture once. The window mode and the quality preset stay the player's.
	// What was last on screen: the saved mode is always "window" from version 3 on (see SaveForWindowedStart). A file without our
	// section was never written by the settings menu: the only thing that leaves "window" in it is a scripted run or the
	// editor, so it is not the player's wish.
	const bool bWindowed = Version > 0 && Settings->GetLastConfirmedFullscreenMode() == EWindowMode::Windowed;
	UE_LOG(LogApex, Display, TEXT("ApexVideo: migrating video settings %d -> %d (was %dx%d, 3D scale %.0f%%, textures %d/%d, %s)"), Version, GVideoVersion,
		Settings->GetScreenResolution().X, Settings->GetScreenResolution().Y, Settings->GetResolutionScaleNormalized() * 100.f, Settings->GetTextureQuality(), Scalability::GetQualityLevels().TextureQuality, bWindowed ? TEXT("windowed") : TEXT("full screen"));
	if (Version < 1)
	{
		const int32 OldLevel = Settings->GetOverallScalabilityLevel();
		if (OldLevel >= 0 && OldLevel <= 3)
		{
			SaveInt(TEXT("Quality"), OldLevel);
		}
		Scalability::FQualityLevels Levels = Scalability::GetQualityLevels();
		if (Levels.TextureQuality == 2)
		{
			Levels.SetTextureQuality(3);
			Scalability::SetQualityLevels(Levels);
			// As SetQuality does: the old High preset meant 4x anisotropy and an 800 MB pool. (Looked at on its own: a file
			// with any one group different has no overall level.)
			Settings->SetTextureQuality(3);
		}
		SaveInt(TEXT("Mode"), int32(EApexVideoMode::Sharp));
	}
	// Version 2: vsync and the 60 fps cap. The defaults file had no Version line, so the engine's own validation threw
	// both away on the first launch. Uncapped, 11-16 ms frames land on a 120 Hz panel for one refresh or two at random,
	// which looks like stutter at any frame rate.
	if (Version < 2)
	{
		Settings->SetVSyncEnabled(true);
		Settings->SetFrameRateLimit(60.f);
		Settings->ApplyNonResolutionSettings();
	}
	// Version 3: full screen is entered after the first frames.
	SaveInt(GFullscreenKey, bWindowed ? 0 : 1);
	SaveForWindowedStart(Settings);
	SaveInt(TEXT("Version"), GVideoVersion);
#endif
}

static float OutputLinesFor(const ApexVideo::FModeSpec& M, const FIntPoint& Size)
{
	const float Lines = M.OutputLines > 0 ? FMath::Min(float(M.OutputLines), float(Size.Y)) : float(Size.Y);
#if PLATFORM_MAC
	const bool bCap = GSafeSession;
#else
	const bool bCap = GMode != EApexVideoMode::Ultra;   // always TSR here: a 4K screen would pay for 4K whatever the 3D size
#endif
	return bCap ? FMath::Min(Lines, 1440.f) : Lines;   // TSR costs twice what MetalFX does per pixel
}

float UApexVideoSubsystem::FullRenderLines(const FIntPoint& Size, float& OutFloor) const
{
	const ApexVideo::FModeSpec& M = ApexVideo::Spec(GMode);
	const float OutLines = OutputLinesFor(M, Size);
	// Small windows: never more than two thirds of the output (Ultra: all of it).
	const float Full = FMath::Min(float(M.RenderLines), OutLines * (GMode == EApexVideoMode::Ultra ? 1.f : 0.67f));
#if PLATFORM_MAC
	OutFloor = FMath::Min(float(M.FloorLines), Full);
#else
	// The table's floors were measured on a 2234-line panel. On a 1080-line screen they lie above Full, which left nothing to give way.
	OutFloor = FMath::Min(float(M.FloorLines), Full * 0.7f);
#endif
	return Full;
}

float UApexVideoSubsystem::MostRenderLines(const FIntPoint& Size) const
{
	float Floor = 0.f;
	const float Full = FullRenderLines(Size, Floor);
	if (CVarHeadroom.GetValueOnGameThread() == 0 || !ApexUpscaler::IsActive())
	{
		return Full;
	}
	const ApexVideo::FModeSpec& M = ApexVideo::Spec(GMode);
	return FMath::Max(Full, FMath::Min(float(M.MostLines), OutputLinesFor(M, Size) * 0.8f));
}

void UApexVideoSubsystem::Levels(const FIntPoint& Size, TArray<float, TInlineAllocator<8>>& Out) const
{
	float Floor = 0.f;
	const float Full = FullRenderLines(Size, Floor);
	const float Most = MostRenderLines(Size);
	Out.Reset();
	for (const float L : { Floor, 0.5f * (Floor + Full), Full, 0.5f * (Full + Most), Most })
	{
		if (Out.Num() == 0 || L > Out.Last() + 8.f)
		{
			Out.Add(L);
		}
	}
}

void UApexVideoSubsystem::SetPercentages(const FIntPoint& Size)
{
#if PLATFORM_IOS
	return; // the Metal mobile device profile selects resolution, not the desktop TSR/MetalFX line targets
#else
	const ApexVideo::FModeSpec& M = ApexVideo::Spec(GMode);
	const float OutLines = OutputLinesFor(M, Size);
	float Floor = 0.f;
	const float Full = FullRenderLines(Size, Floor);
	SetCVar(TEXT("r.SecondaryScreenPercentage.GameViewport"), 100.f * OutLines / float(Size.Y));
	SetCVar(TEXT("r.ScreenPercentage"), FMath::Clamp(100.f * FMath::Max(Full * LinesScale, Floor) / OutLines, 40.f, 100.f));
#endif
}

void UApexVideoSubsystem::Apply()
{
	const FIntPoint Size = ApexVideo::ViewportSize();
	if (Size.Y < 16)
	{
		return;
	}
	SetPercentages(Size);
	if (Size != LastSize)
	{
		LastSize = Size;
		BestUpscaleMs = UpscaleMs = 0.f;
		UpscaleFrames = 0;
		FIntPoint R, O;
		ApexVideo::CurrentSizes(R, O);
		UE_LOG(LogApex, Display, TEXT("ApexVideo: window %dx%d px, 3D shaded at %dx%d, reconstructed to %dx%d (mode %d)"), Size.X, Size.Y, R.X, R.Y, O.X, O.Y, int32(GMode));
	}
}

void UApexVideoSubsystem::Tick(float DeltaTime)
{
	if (ApexVideo::ViewportSize() != LastSize)
	{
		Apply();
		if (LastSize.Y > 0)
		{
			ApexMacWindow::LogWindows();
		}
	}
	if (bEnterFullscreen && LastSize.Y > 0 && ++FramesDrawn > 3)
	{
		bEnterFullscreen = false;
		ApexVideo::SetFullscreen(true);   // at the real pixels of the display the window is on
		ApexMacWindow::LogWindows();
	}
	// Follows the player's frame-rate choice, the measuring runs' override and the cvar.
	static const IConsoleVariable* MaxFps = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"));
	static const IConsoleVariable* VSync = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync"));
	const float Cap = MaxFps ? MaxFps->GetFloat() : 0.f;
	const double Minimum = CVarEvenFrames.GetValueOnGameThread() != 0 && VSync && VSync->GetInt() != 0 && Cap >= 30.f && Cap <= 60.5f ? 1.0 / Cap - 0.0012 : 0.0;
	if (Minimum != MinimumPictureTime)
	{
		MinimumPictureTime = Minimum;
		ApexMacWindow::SetMinimumPictureTime(Minimum);
	}
	ApexThreads::Tick();
	TickToggle();
	if (!PLATFORM_IOS) { TickDynamicResolution(FApp::GetDeltaTime()); }
	if (GCycle.Variants.Num() > 0)
	{
		GCycle.Tick(GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr);
	}
}

void UApexVideoSubsystem::TickToggle()
{
	if (ToggleName.IsEmpty())
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < ToggleNext)
	{
		return;
	}
	ToggleNext = Now + 6.0;
	FString Name = ToggleName, On = TEXT("1"), Off = TEXT("0"), Values;
	if (ToggleName.Split(TEXT(":"), &Name, &Values))
	{
		Values.Split(TEXT("/"), &Off, &On);
	}
	if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name))
	{
		ToggleValue = ToggleValue == 1 ? 0 : 1;
		Var->Set(ToggleValue == 1 ? *On : *Off, ECVF_SetByConsole);
	}
}

void UApexVideoSubsystem::TickLog(float RealDt, float RawGpuMs)
{
	if (!CsvPath.IsEmpty())
	{
		FIntPoint R, O;
		ApexVideo::CurrentSizes(R, O);
		if (CsvRows.Num() == 0)
		{
			CsvRows.Add(TEXT("time,frame_ms,gpu_ms,lines,fast,slow,metalfx_ms,mach_s,toggle"));
		}
		CsvRows.Add(FString::Printf(TEXT("%.4f,%.3f,%.3f,%d,%.2f,%.2f,%.3f,%.4f,%d"), FPlatformTime::Seconds() - GStartTime, RealDt * 1000.f, RawGpuMs, R.Y, FastMs, SlowMs, ApexUpscaler::LastGpuMs(), FPlatformTime::Seconds(), ToggleValue));
	}
	if (bPresentLog)
	{
		TArray<double> Times;
		ApexMacWindow::DrainPresentTimes(Times);
		for (const double T : Times)
		{
			if (LastPresent > 0.0 && T > LastPresent)
			{
				++PresentBuckets[FMath::Clamp(FMath::RoundToInt((T - LastPresent) * 120.0), 1, 5)];
			}
			LastPresent = T;
		}
		PresentLogTime += RealDt;
		if (PresentLogTime > 10.f)
		{
			int32 N = 0;
			for (const int32 B : PresentBuckets) { N += B; }
			UE_LOG(LogApex, Display, TEXT("ApexPresent: even %d, %d pictures in %.0f s, on screen for 1/2/3/4/5+ refreshes of 8.33 ms: %d %d %d %d %d (%.1f%% two)"), MinimumPictureTime > 0.0 ? 1 : 0, N, PresentLogTime,
				PresentBuckets[1], PresentBuckets[2], PresentBuckets[3], PresentBuckets[4], PresentBuckets[5], N > 0 ? 100.f * PresentBuckets[2] / N : 0.f);
			FMemory::Memzero(PresentBuckets);
			PresentLogTime = 0.f;
			if (bPresentAB)
			{
				CVarEvenFrames->Set(CVarEvenFrames.GetValueOnGameThread() == 0 ? 1 : 0, ECVF_SetByConsole);
			}
		}
	}
}

// MetalFX's time at the GPU's full speed for this output size, where it has been measured (M1 Max, 2992x1870, uncapped: 2.81 ms,
// 5th to 95th percentile 2.7-2.9). Under a 60 cap the GPU never runs at full speed, so the session's own best would not show it.
static float KnownUpscaleMs()
{
	static const bool bM1Max = GRHIAdapterName.Contains(TEXT("M1 Max"));
	FIntPoint R, O;
	ApexVideo::CurrentSizes(R, O);
	return bM1Max ? 0.502f * float(O.X) * float(O.Y) * 1e-6f : 0.f;
}

// Keeping 60: the size is chosen from what a frame costs, before frames are missed. The GPU's time falls by about 3 ms for
// every megapixel less, so one step of the right size does it; the picture is then left alone until the bigger size would fit.
void UApexVideoSubsystem::TickDynamicResolution(float RealDt)
{
	constexpr float MsPerMegapixel = 3.f;
	// At a capped 60 the GPU clocks down until a light scene takes 14-16 ms (the same race reads 11.6 ms uncapped), so its
	// time alone proves little: it has to stay at the limit for a third of a second, or come with missed frames.
	constexpr float FullMs = 16.4f;
	constexpr float OverMs = 15.6f;
	constexpr float AimMs = 13.9f;
	constexpr float RoomMs = 14.3f;     // a bigger size has to fit under this
	constexpr float LateMs = 18.5f;

	const float RawMs = float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())) + ApexUpscaler::LastGpuMs();
	TickLog(RealDt, RawMs);
	if (CVarDynamicRes.GetValueOnGameThread() == 0)
	{
		if (LinesScale != 1.f)
		{
			LinesScale = 1.f;
			Apply();
		}
		return;
	}
	// Scene targets never shrink, and growing them (and MetalFX with them) costs a hitch. The post-process chain makes some 50
	// textures for every other size as well. So the picture only ever has one of five sizes, each is drawn once in the first frames
	// of a race, under the loading cover, and the pool keeps their textures (r.RenderTargetPoolMin, DefaultEngine.ini).
	const UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
	if (World && World != PrimedWorld.Get())
	{
		PrimedWorld = World;
		PrimeFrames = World->GetMapName().Contains(TEXT("Race")) ? 14 : 0;
	}
	if (PrimeFrames > 0)
	{
		const FIntPoint Now = ApexVideo::ViewportSize();
		float Low = 0.f;
		if (Now.Y >= 16)
		{
			TArray<float, TInlineAllocator<8>> L;
			Levels(Now, L);
			// The largest first (4 frames), then two frames each on the way down.
			const int32 Level = L.Num() - 1 - FMath::Max(0, (13 - --PrimeFrames) / 2 - 1);
			LinesScale = PrimeFrames > 0 && L.IsValidIndex(Level) ? L[Level] / FullRenderLines(Now, Low) : 1.f;
			SinceStep = 0.f;
			Apply();
		}
		return;
	}
	const float FrameMs = RealDt * 1000.f;
	SinceStep += RealDt;
	SinceUp += RealDt;
	SinceHitch += RealDt;
#if !PLATFORM_MAC
	// A weak graphics card can need more than that for every frame. That is no hitch: go to the smallest picture.
	SlowFrames = RawMs > 45.f ? SlowFrames + 1 : 0;
	if (SlowFrames >= 30)
	{
		SlowFrames = 0;
		float Floor = 0.f;
		const float Full = FullRenderLines(ApexVideo::ViewportSize(), Floor);
		const float Smallest = Full > 0.f ? FMath::Min(1.f, Floor / Full) : 1.f;
		if (LinesScale > Smallest + 0.01f)
		{
			LinesScale = Smallest;
			SinceStep = 0.f;
			Apply();
		}
		return;
	}
#endif
	if (RawMs <= 0.5f || RawMs > 45.f || FrameMs > 70.f)
	{
		SinceHitch = 0.f;   // no reading, or a hitch that has nothing to do with the pixel count (loading, another program)
		return;
	}
	// One slow frame (a shader compile, another program on the GPU) moves the averages by at most a third.
	const float Ms = SlowMs > 0.f ? FMath::Min(RawMs, SlowMs * 1.35f + 1.f) : RawMs;
	FastMs = FastMs <= 0.f ? Ms : FMath::Lerp(FastMs, Ms, 0.35f);
	SlowMs = SlowMs <= 0.f ? Ms : FMath::Lerp(SlowMs, Ms, 0.05f);
	// How fast the GPU is clocked now. MetalFX does the same work every frame, so its time against its own best tells: at a
	// capped 60 a light scene reads 14 ms on a GPU that has slowed down, and only this shows that it would take 10.
	// (Two thirds of its time go with the picture it makes, the rest with the picture it gets: 2.9 ms from 1040 lines, 3.45 from 1300.)
	const float UpMs = ApexUpscaler::LastGpuMs() / (0.65f + 0.35f * LinesScale * LinesScale);
	if (UpMs > 0.3f && UpMs < 12.f)
	{
		UpscaleMs = UpscaleMs <= 0.f ? UpMs : FMath::Lerp(UpscaleMs, UpMs, 0.05f);
		if (BestUpscaleMs <= 0.f)
		{
			BestUpscaleMs = KnownUpscaleMs();
		}
		if (++UpscaleFrames > 60)
		{
			BestUpscaleMs = BestUpscaleMs <= 0.f ? UpscaleMs : FMath::Min(BestUpscaleMs, UpscaleMs);
		}
	}
	const float Slowed = BestUpscaleMs > 0.f ? FMath::Clamp(UpscaleMs / BestUpscaleMs, 1.f, 1.6f) : 1.f;
	const bool bLate = FrameMs > LateMs;
	LateBits = (LateBits << 1) | (bLate ? 1u : 0u);
	const int32 NumLate = FMath::CountBits(uint64(LateBits & 0x3FFFFFFFu));
	// One late frame is not a verdict: the start of a race always has one (a shader, a texture), and it used to cost the picture 160
	// lines for half a minute. Two within half a second are.
	OverFrames = FastMs > (NumLate > 0 ? OverMs : FullMs) ? OverFrames + (NumLate > 1 ? 7 : 1) : 0;
	SteadyTime = NumLate >= 3 && FastMs > 14.f ? 0.f : SteadyTime + RealDt;   // late with the GPU idle is somebody else's doing

	// The counters are two or three frames behind: judge a new size only on frames that were drawn with it.
	if (SinceStep < 0.2f || SinceHitch < 0.6f)
	{
		OverFrames = 0;
		LateBits = 0;
		RoomTime = 0.f;
		RichTime = 0.f;
		return;
	}

	const FIntPoint Size = ApexVideo::ViewportSize();
	float Floor = 0.f;
	const float Full = FullRenderLines(Size, Floor);
	if (Size.Y < 16 || Full <= Floor + 1.f)
	{
		return;
	}
	const float Aspect = float(Size.X) / float(Size.Y);
	const float Lines = FMath::Max(Full * LinesScale, Floor);
	const float Megapixels = Lines * Lines * Aspect * 1e-6f;
	const float MinStep = Full * 0.04f;
	TArray<float, TInlineAllocator<8>> Sizes;
	Levels(Size, Sizes);
	// The largest of the five sizes that is not over what was asked for, and at least one away from the present one.
	auto Snap = [&](float Wanted, bool bUp)
	{
		float Best = bUp ? Lines : Sizes[0];
		for (const float L : Sizes)
		{
			if (L <= Wanted + 1.f && (bUp ? L > Lines + 1.f : L < Lines - 1.f))
			{
				Best = L;
			}
		}
		return Best;
	};
	auto Step = [&](float Asked, const TCHAR* Why)
	{
		const float NewLines = Snap(Asked, Asked > Lines);
		if (CVarDynamicResLog.GetValueOnGameThread() != 0)
		{
			UE_LOG(LogApex, Display, TEXT("ApexVideo: 3D %.0f -> %.0f lines (%s, gpu %.1f / %.1f ms at %.0f%% speed (MetalFX %.2f, best %.2f), %d late, frame %.1f ms)"), Lines, NewLines, Why, FastMs, SlowMs, 100.f / Slowed, UpscaleMs, BestUpscaleMs, NumLate, FrameMs);
		}
		LinesScale = NewLines / Full;
		// What the average will read at the new size, so the next decision does not start from the old one.
		const float Change = (NewLines * NewLines * Aspect * 1e-6f - Megapixels) * MsPerMegapixel;
		SlowMs = FMath::Max(1.f, SlowMs + Change);
		FastMs = FMath::Max(1.f, FastMs + Change);
		SinceStep = 0.f;
		OverFrames = 0;
		LateBits = 0;
		RoomTime = 0.f;
		RichTime = 0.f;
		Apply();
	};
	// What the frame takes at the GPU's full speed. A frame lost while the GPU idles along at 75% is not cured by fewer pixels: it
	// only slows down further (canyon, capped, 80 s each: 1.3% of frames late at 1040 lines, 1.0% at 880, both reading 15 ms).
	const float Cost = FMath::Max(FastMs, SlowMs) / Slowed;
	const float Steady = SlowMs / Slowed;      // without the spike of the late frame itself
	constexpr float HeavyMs = 12.8f;
	auto LinesAt = [&](float FromMs, float Target) { return FMath::Sqrt(FMath::Max(Megapixels + (Target - FromMs) / MsPerMegapixel, 0.1f) * 1e6f / Aspect); };

	// More than the mode's own size: only what is left over.
	if (LinesScale > 1.001f)
	{
		constexpr float KeepMs = 13.4f;
		if ((NumLate > 0 && FastMs > 14.f) || FastMs > 16.2f || Cost > KeepMs || Lines > MostRenderLines(Size) + 1.f)
		{
			const bool bHurt = NumLate > 0;
			RichDelay = bHurt ? FMath::Min(RichDelay * 3.f, 180.f) : SinceUp < 15.f ? FMath::Min(RichDelay * 2.f, 60.f) : 6.f;   // no hunting
			++NumDown;
			Step(bHurt ? Full : FMath::Clamp(LinesAt(Cost, 12.2f), Full, FMath::Max(Full, Lines - MinStep)), bHurt ? TEXT("headroom gone, late") : TEXT("headroom shrinking"));
		}
		return;
	}

	// Fewer pixels only help when the pixels are what takes the time: frames missed with a light scene on a slowed-down GPU are a
	// busy processor or another program.
	const bool bMissing = Steady > HeavyMs && (NumLate >= 5 ? FastMs > 14.f : NumLate >= 2 && FastMs > 15.f);
	// Full to the brim but on time is not a reason either: the picture used to sit at 880 lines for minutes, with nothing gained.
	const bool bFull = OverFrames >= 20 && Steady > (NumLate > 0 ? HeavyMs : 14.8f);
	if ((bFull || bMissing) && Lines > Floor + 1.f)
	{
		const float Want = Megapixels - FMath::Max(FastMs - AimMs, 0.f) / MsPerMegapixel;
		// Half way down first, unless frames are being lost in a row: the reading above is mostly the clock.
		const float Lowest = NumLate >= 4 ? Floor : FMath::Max(Floor, FMath::Min(Lines - MinStep, Lines - 0.5f * (Full - Floor)));
		const float NewLines = FMath::Clamp(FMath::Sqrt(FMath::Max(Want, 0.1f) * 1e6f / Aspect), Lowest, FMath::Max(Lowest, Lines - MinStep));
		// A size that did not hold: leave it alone for longer.
		RetryDelay = SinceUp < 5.f ? FMath::Min(RetryDelay * 2.f, 40.f) : 4.f;
		++NumDown;
		Step(FMath::Max(NewLines, Floor), bMissing ? TEXT("frames missed") : TEXT("over budget"));
		return;
	}
	if (LinesScale >= 0.999f)
	{
		const float Most = MostRenderLines(Size);
		const float Fits = FMath::Min(Most, LinesAt(Cost, 12.2f));
		RichTime = LateBits == 0 && Snap(Fits, true) > Lines + 1.f ? RichTime + RealDt : 0.f;
		if (RichTime > RichDelay)
		{
			SinceUp = 0.f;
			++NumUp;
			Step(Fits, TEXT("headroom"));
		}
		return;
	}
	if (LinesScale < 0.999f)
	{
		// Up only as far as the predicted cost allows, and never for less than a visible step.
		const float Room = Megapixels + FMath::Max(RoomMs - FMath::Max(SlowMs, FastMs), 12.2f - Cost) / MsPerMegapixel;
		const float Fits = FMath::Min(Full, FMath::Sqrt(FMath::Max(Room, 0.1f) * 1e6f / Aspect));
		const bool bRoom = Snap(Fits, true) > Lines + 1.f && LateBits == 0;
		RoomTime = bRoom ? RoomTime + RealDt : 0.f;
		if (RoomTime > FMath::Max(1.5f, SinceUp < 60.f ? RetryDelay * 0.5f : 1.5f))
		{
			SinceUp = 0.f;
			++NumUp;
			Step(Fits, TEXT("room"));
		}
		else if (SteadyTime > RetryDelay * 2.f && SlowMs < OverMs)
		{
			// At a capped 60 the GPU slows its clock until a light scene looks heavy; the only way to know is to try.
			SinceUp = 0.f;
			SteadyTime = 0.f;
			++NumUp;
			Step(FMath::Min(Full, Lines + FMath::Max(MinStep, (Full - Floor) * 0.5f)), TEXT("steady, trying"));
		}
	}
}
