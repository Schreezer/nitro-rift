#include "ApexVideo.h"
#include "ApexTypes.h"
#include "ApexMacWindow.h"
#include "ApexUpscaler.h"
#include "ApexEnvironment.h"
#include "UObject/UObjectIterator.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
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
	constexpr int32 GDefaultQuality = 2;   // High

	TAutoConsoleVariable<float> CVarMotionBlur(TEXT("apex.Video.MotionBlur"), 0.f,
		TEXT("Player motion blur, 0 (off, default) to 1. Even at 1 it is a short shutter; the frame's outer edge blur is separate."));
	TAutoConsoleVariable<int32> CVarDynamicRes(TEXT("apex.Video.DynamicRes"), 1,
		TEXT("1: the 3D view drops toward the video mode's floor before the GPU misses 60 fps, in one step of the right size, and climbs back. 0 pins it."));
	TAutoConsoleVariable<int32> CVarEvenFrames(TEXT("apex.Video.EvenFrames"), 1,
		TEXT("1: at a capped 60, every picture stays on screen for a full 1/60 s (two refreshes of a 120 Hz panel, never one or three). 0: shown the moment it is done."));
	TAutoConsoleVariable<int32> CVarDynamicResLog(TEXT("apex.Video.DynamicRes.Log"), 0, TEXT("1: log every change of the dynamic 3D resolution."));

	/**
	 * Races lit by Lumen hang the GPU within minutes on an M1 Max with macOS 27.2: 11 of 16 long harbor races ended that way,
	 * at 1280x720 and at 2992x1870, with MetalFX and with TSR, and the engine cannot go on after it. None of the races with
	 * the fast lighting did. The cause is somewhere in the engine's geometry work and not known yet, so Epic uses the fast
	 * lighting too. apex.World.FullGI 1, by hand or on the command line, still turns Lumen on.
	 */
	TAutoConsoleVariable<int32> CVarAllowLumen(TEXT("apex.Video.AllowLumen"), 0, TEXT("1: the Epic preset lights the race with Lumen (GPU hangs, see ApexVideo.cpp). 0: every preset uses the fast lighting."));

	EApexVideoMode GMode = EApexVideoMode::Sharp;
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
	const EWindowMode::Type Mode = Settings->GetFullscreenMode();
	Settings->SetFullscreenMode(EWindowMode::Windowed);
	Settings->SaveSettings();
	Settings->SetFullscreenMode(Mode);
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
		{ 1440,  800,  720 },   // Performance
		{    0,  900,  800 },   // Balanced
		{    0, 1040,  880 },   // Sharp (default)
		{    0, 1400, 1100 },   // Ultra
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
	GMode = EApexVideoMode(FMath::Clamp(int32(Mode), 0, int32(EApexVideoMode::Num) - 1));
	SaveInt(TEXT("Mode"), int32(GMode));
	if (UApexVideoSubsystem* Sub = GSubsystem.Get())
	{
		Sub->Apply();
	}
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
		if (GQuality == 2)
		{
			Settings->SetTextureQuality(3);   // the shipping High preset keeps Epic textures: 32 GB of unified memory
		}
		Settings->ApplySettings(false);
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
}

bool ApexVideo::IsFrameRateCapped()
{
	const UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	return !Settings || Settings->GetFrameRateLimit() > 0.f;
}

void ApexVideo::SetFrameRateCapped(bool bCapped)
{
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
	if (!HasCommandLineWindow())   // scripted runs neither leave the marker nor use it up
	{
		GLog->AddOutputDevice(&GMetalFailureWatch);
		if (IFileManager::Get().FileExists(*GpuCrashMarker()))
		{
			IFileManager::Get().Delete(*GpuCrashMarker());
			GSafeSession = true;
			IConsoleManager::Get().FindConsoleVariable(TEXT("apex.Video.MetalFX"))->Set(0, ECVF_SetByGameSetting);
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
	bEnterFullscreen = Wanted != 0 && !GIsEditor && !HasCommandLineWindow();
	const TCHAR* Cmd = FCommandLine::Get();
	if ((FParse::Param(Cmd, TEXT("ApexPerfLog")) || FCString::Stristr(Cmd, TEXT("ApexPerfAB="))) && !FParse::Param(Cmd, TEXT("ApexPerfCapped")))
	{
		// Measuring runs go as fast as they can, whatever the player chose. Console priority, so nothing is saved.
		IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync"))->Set(0, ECVF_SetByConsole);
		IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"))->Set(0, ECVF_SetByConsole);
	}
	FParse::Value(Cmd, TEXT("ApexVideoCsv="), CsvPath);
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
	int32 Version = 0;
	GConfig->GetInt(GSection, TEXT("Version"), Version, GGameUserSettingsIni);
	if (Version >= GVideoVersion || GIsEditor)
	{
		return;
	}
	// Before version 1 the window was sized in desktop points and the 3D view was 67% of that: soft on any Retina
	// display. Give those files the new picture once. The window mode and the quality preset stay the player's.
	UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!Settings || HasCommandLineWindow())
	{
		return;   // a test run with its own window must not use up the player's one-time migration
	}
	// What was last on screen: the saved mode is always "window" from version 3 on (see SaveForWindowedStart).
	const bool bWindowed = Settings->GetLastConfirmedFullscreenMode() == EWindowMode::Windowed;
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
		if (bWindowed)
		{
			ApexVideo::SetFullscreen(false);   // the old window size was in points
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
}

static float OutputLinesFor(const ApexVideo::FModeSpec& M, const FIntPoint& Size)
{
	const float Lines = M.OutputLines > 0 ? FMath::Min(float(M.OutputLines), float(Size.Y)) : float(Size.Y);
	return GSafeSession ? FMath::Min(Lines, 1440.f) : Lines;   // TSR costs twice what MetalFX does per pixel
}

float UApexVideoSubsystem::FullRenderLines(const FIntPoint& Size, float& OutFloor) const
{
	const ApexVideo::FModeSpec& M = ApexVideo::Spec(GMode);
	const float OutLines = OutputLinesFor(M, Size);
	// Small windows: never more than two thirds of the output (Ultra: all of it).
	const float Full = FMath::Min(float(M.RenderLines), OutLines * (GMode == EApexVideoMode::Ultra ? 1.f : 0.67f));
	OutFloor = FMath::Min(float(M.FloorLines), Full);
	return Full;
}

void UApexVideoSubsystem::SetPercentages(const FIntPoint& Size)
{
	const ApexVideo::FModeSpec& M = ApexVideo::Spec(GMode);
	const float OutLines = OutputLinesFor(M, Size);
	float Floor = 0.f;
	const float Full = FullRenderLines(Size, Floor);
	SetCVar(TEXT("r.SecondaryScreenPercentage.GameViewport"), 100.f * OutLines / float(Size.Y));
	SetCVar(TEXT("r.ScreenPercentage"), FMath::Clamp(100.f * FMath::Max(Full * LinesScale, Floor) / OutLines, 40.f, 100.f));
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
	TickDynamicResolution(FApp::GetDeltaTime());
}

void UApexVideoSubsystem::TickLog(float RealDt, float RawGpuMs)
{
	if (!CsvPath.IsEmpty())
	{
		FIntPoint R, O;
		ApexVideo::CurrentSizes(R, O);
		if (CsvRows.Num() == 0)
		{
			CsvRows.Add(TEXT("time,frame_ms,gpu_ms,lines,fast,slow"));
		}
		CsvRows.Add(FString::Printf(TEXT("%.4f,%.3f,%.3f,%d,%.2f,%.2f"), FPlatformTime::Seconds() - GStartTime, RealDt * 1000.f, RawGpuMs, R.Y, FastMs, SlowMs));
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
		if (LinesScale < 1.f)
		{
			LinesScale = 1.f;
			Apply();
		}
		return;
	}
	const float FrameMs = RealDt * 1000.f;
	SinceStep += RealDt;
	SinceUp += RealDt;
	SinceHitch += RealDt;
	if (RawMs <= 0.5f || RawMs > 45.f || FrameMs > 70.f)
	{
		SinceHitch = 0.f;   // no reading, or a hitch that has nothing to do with the pixel count (loading, another program)
		return;
	}
	// One slow frame (a shader compile, another program on the GPU) moves the averages by at most a third.
	const float Ms = SlowMs > 0.f ? FMath::Min(RawMs, SlowMs * 1.35f + 1.f) : RawMs;
	FastMs = FastMs <= 0.f ? Ms : FMath::Lerp(FastMs, Ms, 0.35f);
	SlowMs = SlowMs <= 0.f ? Ms : FMath::Lerp(SlowMs, Ms, 0.05f);
	const bool bLate = FrameMs > LateMs;
	LateBits = (LateBits << 1) | (bLate ? 1u : 0u);
	const int32 NumLate = FMath::CountBits(uint64(LateBits & 0x3FFFFFFFu));
	OverFrames = FastMs > (NumLate > 0 ? OverMs : FullMs) ? OverFrames + (NumLate > 0 ? 7 : 1) : 0;
	SteadyTime = bLate && FastMs > 14.f ? 0.f : SteadyTime + RealDt;   // late with the GPU idle is somebody else's doing

	// The counters are two or three frames behind: judge a new size only on frames that were drawn with it.
	if (SinceStep < 0.2f || SinceHitch < 0.6f)
	{
		OverFrames = 0;
		LateBits = 0;
		RoomTime = 0.f;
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
	auto Step = [&](float NewLines, const TCHAR* Why)
	{
		if (CVarDynamicResLog.GetValueOnGameThread() != 0)
		{
			UE_LOG(LogApex, Display, TEXT("ApexVideo: 3D %.0f -> %.0f lines (%s, gpu %.1f / %.1f ms, frame %.1f ms)"), Lines, NewLines, Why, FastMs, SlowMs, FrameMs);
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
		Apply();
	};

	const bool bMissing = NumLate >= 2 && FastMs > (NumLate >= 4 ? 14.f : 15.f);
	if ((OverFrames >= 20 || bMissing) && Lines > Floor + 1.f)
	{
		const float Want = Megapixels - FMath::Max(FastMs - AimMs, 0.f) / MsPerMegapixel;
		const float NewLines = FMath::Clamp(FMath::Sqrt(FMath::Max(Want, 0.1f) * 1e6f / Aspect), Floor, Lines - MinStep);
		// A size that did not hold: leave it alone for longer.
		RetryDelay = SinceUp < 5.f ? FMath::Min(RetryDelay * 2.f, 40.f) : 4.f;
		++NumDown;
		Step(FMath::Max(NewLines, Floor), bMissing ? TEXT("frames missed") : TEXT("over budget"));
		return;
	}
	if (LinesScale < 0.999f)
	{
		// Up only as far as the predicted cost allows, and never for less than a visible step.
		const float Room = Megapixels + (RoomMs - FMath::Max(SlowMs, FastMs)) / MsPerMegapixel;
		const float Fits = FMath::Min(Full, FMath::Sqrt(FMath::Max(Room, 0.1f) * 1e6f / Aspect));
		const bool bRoom = Fits >= FMath::Min(Lines + MinStep, Full) && LateBits == 0;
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
