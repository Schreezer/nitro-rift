#include "ApexVideo.h"
#include "ApexTypes.h"
#include "ApexUpscaler.h"
#include "ApexEnvironment.h"
#include "UObject/UObjectIterator.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "RHI.h"
#include "RHIStats.h"
#include "Scalability.h"
#include "UnrealClient.h"

namespace
{
	const TCHAR* GSection = TEXT("ApexVideo");
	constexpr int32 GVideoVersion = 2;
	constexpr int32 GDefaultQuality = 2;   // High

	TAutoConsoleVariable<float> CVarMotionBlur(TEXT("apex.Video.MotionBlur"), 0.f,
		TEXT("Player motion blur, 0 (off, default) to 1. Even at 1 it is a short shutter; the frame's outer edge blur is separate."));
	TAutoConsoleVariable<int32> CVarDynamicRes(TEXT("apex.Video.DynamicRes"), 1,
		TEXT("1: the 3D view drops in small steps toward the video mode's floor while the GPU cannot hold 60 fps, and climbs back."));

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

	void SaveInt(const TCHAR* Key, int32 Value)
	{
		if (GConfig)
		{
			GConfig->SetInt(GSection, Key, Value, GGameUserSettingsIni);
			GConfig->Flush(false, GGameUserSettingsIni);
		}
	}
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
	Migrate();
	MatchDisplay();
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
	bReady = false;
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
	const bool bWindowed = Settings->GetFullscreenMode() == EWindowMode::Windowed;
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
	Settings->SetVSyncEnabled(true);
	Settings->SetFrameRateLimit(60.f);
	Settings->ApplyNonResolutionSettings();
	Settings->SaveSettings();
	SaveInt(TEXT("Version"), GVideoVersion);
}

void UApexVideoSubsystem::MatchDisplay()
{
	// Borderless full screen renders at the saved resolution and lets the window server stretch it. Keep that equal to
	// the display's real pixels, on whatever display the game starts.
	UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!Settings || GIsEditor || HasCommandLineWindow() || Settings->GetFullscreenMode() == EWindowMode::Windowed)
	{
		return;
	}
	const FIntPoint Desktop = Settings->GetDesktopResolution();
	if (Desktop.X > 0 && Settings->GetScreenResolution() != Desktop)
	{
		UE_LOG(LogApex, Display, TEXT("ApexVideo: full screen %dx%d -> the display's own %dx%d"), Settings->GetScreenResolution().X, Settings->GetScreenResolution().Y, Desktop.X, Desktop.Y);
		ApexVideo::SetFullscreen(true);
	}
}

void UApexVideoSubsystem::SetPercentages(const FIntPoint& Size)
{
	const ApexVideo::FModeSpec& M = ApexVideo::Spec(GMode);
	const float OutLines = M.OutputLines > 0 ? FMath::Min(float(M.OutputLines), float(Size.Y)) : float(Size.Y);
	// Small windows: never more than two thirds of the output (Ultra: all of it).
	const float FullRender = FMath::Min(float(M.RenderLines), OutLines * (GMode == EApexVideoMode::Ultra ? 1.f : 0.67f));
	const float Render = FMath::Max(FullRender * LinesScale, FMath::Min(float(M.FloorLines), FullRender));
	SetCVar(TEXT("r.SecondaryScreenPercentage.GameViewport"), 100.f * OutLines / float(Size.Y));
	SetCVar(TEXT("r.ScreenPercentage"), FMath::Clamp(100.f * Render / OutLines, 40.f, 100.f));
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
	}
	TickDynamicResolution(FApp::GetDeltaTime());
}

void UApexVideoSubsystem::TickDynamicResolution(float RealDt)
{
	if (CVarDynamicRes.GetValueOnGameThread() == 0)
	{
		if (LinesScale < 1.f)
		{
			LinesScale = 1.f;
			Apply();
		}
		return;
	}
	const float Ms = float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())) + ApexUpscaler::LastGpuMs();
	if (Ms <= 0.5f || Ms > 60.f)
	{
		return;   // no reading, or a hitch that has nothing to do with the pixel count
	}
	GpuMs = GpuMs <= 0.f ? Ms : FMath::Lerp(GpuMs, Ms, 0.08f);
	const float FrameMs = FMath::Min(RealDt * 1000.f, 60.f);
	SmoothFrameMs = SmoothFrameMs <= 0.f ? FrameMs : FMath::Lerp(SmoothFrameMs, FrameMs, 0.08f);
	SinceStepUp += RealDt;

	// Late means the GPU is over budget and frames really are late: at a capped 60 fps the GPU clocks down, and its time
	// alone would say "full" with plenty in hand.
	const bool bLate = GpuMs > 15.8f && SmoothFrameMs > 17.2f;
	const bool bHolding = SmoothFrameMs < 17.2f;
	OverTime = bLate ? OverTime + RealDt : 0.f;
	UnderTime = bHolding ? UnderTime + RealDt : 0.f;

	// Few, small steps (5% of the lines); every one is a new view size, so do not hunt.
	if (OverTime > 0.35f && LinesScale > 0.801f)
	{
		// A step up that did not hold makes the next try wait longer.
		RetryDelay = SinceStepUp < 6.f ? FMath::Min(RetryDelay * 2.f, 60.f) : RetryDelay;
		LinesScale = FMath::Max(0.8f, LinesScale - 0.05f);
		OverTime = 0.f;
		Apply();
	}
	else if (LinesScale < 0.999f && UnderTime > (GpuMs < 13.5f ? 1.5f : RetryDelay))
	{
		LinesScale = FMath::Min(1.f, LinesScale + 0.05f);
		UnderTime = 0.f;
		SinceStepUp = 0.f;
		Apply();
	}
}
