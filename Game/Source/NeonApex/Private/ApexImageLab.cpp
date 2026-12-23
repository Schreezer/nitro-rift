#include "ApexImageLab.h"
#include "ApexRaceGameMode.h"
#include "ApexSpeedLook.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTrafficCar.h"
#include "ApexTypes.h"
#include "ApexUpscaler.h"
#include "ApexVehicle.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "RHI.h"
#include "RHIStats.h"
#include "UnrealClient.h"
#include "UnrealEngine.h"
#include "Widgets/SWindow.h"
#if WITH_EDITOR
#include "ShaderCompiler.h"
#endif

namespace
{
	constexpr int32 LabSettleFrames = 110;   // TSR / Lumen history and streaming after a change
	constexpr int32 LabMeasureFrames = 100;
	constexpr int32 LabTailFrames = 6;       // after the shot
	constexpr float LabStep = 1.f / 60.f;

	FApexSpeedLook LegacyLook(float S, float N, float Shock)
	{
		FApexSpeedLook L;
		L.MotionBlurAmount = FMath::Clamp(FMath::Lerp(0.1f, 0.5f, FMath::Pow(S, 1.5f)) + 0.2f * N, 0.f, 0.75f);
		L.MotionBlurMax = FMath::Lerp(2.5f, 7.f, S) + 3.f * N;
		L.SceneFringe = 0.25f * S + 1.5f * N + 3.5f * Shock;
		L.Vignette = 0.32f + 0.38f * N + 0.2f * Shock;
		L.SpeedPP = FMath::Clamp(ApexSpeedLook::Smooth(0.45f, 1.f, S) * 0.75f + 0.35f * N + 0.5f * Shock, 0.f, 1.f);
		L.NitroPP = FMath::Clamp(N * 0.8f + Shock, 0.f, 1.f);
		L.LineIntensity = 0.32f + 0.3f * L.NitroPP;
		return L;
	}
}

bool UApexImageLab::ShouldCreateSubsystem(UObject* Outer) const
{
	static const bool bWanted = FCString::Stristr(FCommandLine::Get(), TEXT("-ApexImageLab=")) != nullptr;
	return bWanted && Super::ShouldCreateSubsystem(Outer);
}

TStatId UApexImageLab::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UApexImageLab, STATGROUP_Tickables);
}

void UApexImageLab::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	FString Path;
	if (InWorld.IsGameWorld() && FParse::Value(FCommandLine::Get(), TEXT("ApexImageLab="), Path) && Load(Path))
	{
		bActive = true;
		StartTime = FPlatformTime::Seconds();
	}
}

bool UApexImageLab::Load(const FString& Path)
{
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *Path))
	{
		UE_LOG(LogApex, Warning, TEXT("ApexImageLab: cannot read %s"), *Path);
		return false;
	}
	for (const FString& Raw : Lines)
	{
		const FString Line = Raw.TrimStartAndEnd();
		FString Head, Body, Kind, Name;
		if (Line.IsEmpty() || Line.StartsWith(TEXT("#")) || !Line.Split(TEXT("|"), &Head, &Body))
		{
			continue;
		}
		Head.TrimStartAndEndInline();
		if (!Head.Split(TEXT(" "), &Kind, &Name))
		{
			continue;
		}
		Name.TrimStartAndEndInline();
		if (Kind == TEXT("spot"))
		{
			TArray<FString> P;
			Body.TrimStartAndEnd().ParseIntoArrayWS(P);
			if (P.Num() >= 5)
			{
				Spots.Add({ Name, FCString::Atoi(*P[0]), FCString::Atoi(*P[1]), FCString::Atof(*P[2]), FCString::Atof(*P[3]), FCString::Atof(*P[4]) });
			}
		}
		else if (Kind == TEXT("var"))
		{
			FVar V;
			V.Name = Name;
			TArray<FString> Cmds;
			Body.ParseIntoArray(Cmds, TEXT(";"), true);
			for (const FString& C : Cmds)
			{
				const FString T = C.TrimStartAndEnd();
				if (!T.IsEmpty())
				{
					V.Commands.Add(T);
				}
			}
			Vars.Add(MoveTemp(V));
		}
	}
	UE_LOG(LogApex, Display, TEXT("ApexImageLab: %d spots, %d variants from %s"), Spots.Num(), Vars.Num(), *Path);
	return Spots.Num() > 0 && Vars.Num() > 0;
}

bool UApexImageLab::Prepare()
{
	UWorld* World = GetWorld();
	AApexTrack* T = AApexTrack::Get(World);
	AApexRaceGameMode* GM = AApexRaceGameMode::Get(World);
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!T || !T->IsBuilt() || !GM || !PC || !GM->GetPlayerVehicle())
	{
		return false;
	}
	Track = T;
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Cam = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, P);
	if (!Cam)
	{
		return false;
	}
	UCameraComponent* C = Cam->GetCameraComponent();
	C->bConstrainAspectRatio = false;
	C->SetFieldOfView(104.f);   // chase camera near top speed
	if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/NeonApex/Materials/M_Apex_SpeedPP.M_Apex_SpeedPP"), nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		SpeedMID = UMaterialInstanceDynamic::Create(M, this);
		C->PostProcessSettings.AddBlendable(SpeedMID, 1.f);
	}

	// Player car first, rivals after it.
	Cars.Add(GM->GetPlayerVehicle());
	for (const TObjectPtr<AApexVehicle>& V : GM->GetVehicles())
	{
		if (V && V != Cars[0])
		{
			Cars.Add(V);
		}
	}
	for (AApexVehicle* Car : Cars)
	{
		Car->SetPreviewMode(true);
		Car->SetActorRotation(FRotator::ZeroRotator, ETeleportType::TeleportPhysics);
		float MinZ = TNumericLimits<float>::Max();
		TInlineComponentArray<UStaticMeshComponent*> Meshes(Car);
		for (UStaticMeshComponent* M : Meshes)
		{
			if (M && M->IsRegistered() && M->IsVisible() && M->GetStaticMesh() && !M->GetName().StartsWith(TEXT("FX_")))
			{
				M->UpdateBounds();
				const FBox MB = M->Bounds.GetBox();
				if (MB.GetSize().Z < 250.f)
				{
					MinZ = FMath::Min(MinZ, float(MB.Min.Z));
				}
			}
		}
		RideOffset.Add(MinZ < TNumericLimits<float>::Max() ? FMath::Clamp(float(Car->GetActorLocation().Z) - MinZ, 0.f, 150.f) : 50.f);
	}
	PC->ConsoleCommand(TEXT("DisableAllScreenMessages"));
	FApp::SetFixedDeltaTime(LabStep);
	FApp::SetUseFixedTimeStep(true);

	FDisplayMetrics Metrics;
	FDisplayMetrics::RebuildDisplayMetrics(Metrics);
	UE_LOG(LogApex, Display, TEXT("ApexImageLab: display %dx%d, work area %d,%d-%d,%d"), Metrics.PrimaryDisplayWidth, Metrics.PrimaryDisplayHeight,
		Metrics.PrimaryDisplayWorkAreaRect.Left, Metrics.PrimaryDisplayWorkAreaRect.Top, Metrics.PrimaryDisplayWorkAreaRect.Right, Metrics.PrimaryDisplayWorkAreaRect.Bottom);
	return true;
}

void UApexImageLab::StartRun()
{
	APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0);
	bShot = true;
	bMeasure = true;
	bProfile = false;
	FApexSpeedLook Look = LegacyLook(0.f, 0.f, 0.f);
	bool bOldMask = false;
	for (const FString& Cmd : Vars[VarIndex].Commands)
	{
		TArray<FString> P;
		Cmd.ParseIntoArrayWS(P);
		if (P[0] == TEXT("@out") && P.Num() > 1)
		{
			FString X, Y;
			if (P[1].Split(TEXT("x"), &X, &Y))
			{
				FSystemResolution::RequestResolutionChange(FCString::Atoi(*X), FCString::Atoi(*Y), EWindowMode::Windowed);
			}
		}
		else if (P[0] == TEXT("@look") && P.Num() > 4)
		{
			const float S = FCString::Atof(*P[2]), N = FCString::Atof(*P[3]), K = FCString::Atof(*P[4]);
			bOldMask = P[1] == TEXT("old");
			if (bOldMask)
			{
				Look = LegacyLook(S, N, K);
			}
			else
			{
				FApexSpeedLookInput In;
				In.SpeedFrac = S; In.Nitro = N; In.ShockFlash = K;
				In.MotionBlur = P.Num() > 5 ? FCString::Atof(*P[5]) : 0.f;
				Look = ApexSpeedLook::Compute(In);
			}
		}
		else if (P[0] == TEXT("@shotonly")) { bMeasure = false; }
		else if (P[0] == TEXT("@noshot")) { bShot = false; }
		else if (P[0] == TEXT("@pp")) {}   // below, after the camera look
		else if (P[0] == TEXT("@profile")) { bProfile = true; }
		else if (P[0] == TEXT("@hud") && P.Num() > 1) { bHud = P[1] != TEXT("0"); }
		else if (IConsoleVariable* Var = P.Num() > 1 ? IConsoleManager::Get().FindConsoleVariable(*P[0]) : nullptr)
		{
			if (!Undo.ContainsByPredicate([&P](const TPair<FString, FString>& U) { return U.Key == P[0]; }))
			{
				Undo.Add({ P[0], Var->GetString() });
			}
			Var->Set(*P[1], ECVF_SetByConsole);
		}
		else
		{
			UE_LOG(LogApex, Warning, TEXT("ApexImageLab: no cvar for '%s', running it as a command"), *Cmd);
			if (PC)
			{
				PC->ConsoleCommand(Cmd);
			}
		}
	}
	FPostProcessSettings& PP = Cam->GetCameraComponent()->PostProcessSettings;
	// "@pp Field value": any float / vector4 / bool field of the camera's post-process settings, for this variant only.
	for (const TPair<FString, FString>& O : PPOverrides)
	{
		if (FBoolProperty* On = FindFProperty<FBoolProperty>(FPostProcessSettings::StaticStruct(), *(TEXT("bOverride_") + O.Key)))
		{
			On->SetPropertyValue_InContainer(&PP, false);
		}
	}
	PPOverrides.Reset();
	for (const FString& Cmd : Vars[VarIndex].Commands)
	{
		TArray<FString> P;
		Cmd.ParseIntoArrayWS(P);
		FProperty* Field = P.Num() > 2 && P[0] == TEXT("@pp") ? FindFProperty<FProperty>(FPostProcessSettings::StaticStruct(), *P[1]) : nullptr;
		FBoolProperty* On = Field ? FindFProperty<FBoolProperty>(FPostProcessSettings::StaticStruct(), *(TEXT("bOverride_") + P[1])) : nullptr;
		if (Field && On)
		{
			On->SetPropertyValue_InContainer(&PP, true);
			const float V = FCString::Atof(*P[2]);
			if (FFloatProperty* F = CastField<FFloatProperty>(Field)) { F->SetPropertyValue_InContainer(&PP, V); }
			else if (FBoolProperty* B = CastField<FBoolProperty>(Field)) { B->SetPropertyValue_InContainer(&PP, V != 0.f); }
			else if (CastField<FStructProperty>(Field)) { *Field->ContainerPtrToValuePtr<FVector4>(&PP) = FVector4(V, V, V, 1.f); }
			PPOverrides.Add({ P[1], P[2] });
		}
		else if (P[0] == TEXT("@pp"))
		{
			UE_LOG(LogApex, Warning, TEXT("ApexImageLab: no post-process field '%s'"), *Cmd);
		}
	}
	PP.bOverride_MotionBlurAmount = true;     PP.MotionBlurAmount = Look.MotionBlurAmount;
	PP.bOverride_MotionBlurMax = true;        PP.MotionBlurMax = Look.MotionBlurMax;
	PP.bOverride_SceneFringeIntensity = true; PP.SceneFringeIntensity = Look.SceneFringe;
	PP.bOverride_VignetteIntensity = true;    PP.VignetteIntensity = Look.Vignette;
	if (SpeedMID)
	{
		SpeedMID->SetScalarParameterValue(ApexConst::ParamSpeed, Look.SpeedPP);
		SpeedMID->SetScalarParameterValue(ApexConst::ParamNitro, Look.NitroPP);
		SpeedMID->SetScalarParameterValue(TEXT("LineIntensity"), Look.LineIntensity);
		if (bOldMask)
		{
			SpeedMID->SetScalarParameterValue(TEXT("EdgeStart"), 0.12f);
			SpeedMID->SetScalarParameterValue(TEXT("EdgeEnd"), 0.75f);
			SpeedMID->SetScalarParameterValue(TEXT("BlurStrength"), 0.08f);
		}
		else
		{
			// Back to the master's own values.
			for (const TCHAR* Name : { TEXT("EdgeStart"), TEXT("EdgeEnd"), TEXT("BlurStrength") })
			{
				float V = 0.f;
				if (SpeedMID->GetScalarParameterDefaultValue(FName(Name), V))
				{
					SpeedMID->SetScalarParameterValue(FName(Name), V);
				}
			}
		}
		if (PP.WeightedBlendables.Array.Num())
		{
			PP.WeightedBlendables.Array[0].Weight = (Look.SpeedPP > 0.01f || Look.NitroPP > 0.01f) ? 1.f : 0.f;
		}
	}
	for (TActorIterator<AApexTrafficCar> It(GetWorld()); It; ++It)
	{
		It->SetActorHiddenInGame(true);   // the race keeps spawning them
	}
	if (PC && PC->MyHUD)
	{
		PC->MyHUD->bShowHUD = bHud;
	}
	Gpu.Reset();
	Wall.Reset();
	Upscale.Reset();
	Frame = 0;
}

void UApexImageLab::EndRun()
{
	auto Mean = [](const TArray<float>& V) { double Sum = 0.0; for (float X : V) { Sum += X; } return V.Num() ? float(Sum / V.Num()) : 0.f; };
	Gpu.Sort();
	const float Median = Gpu.Num() ? Gpu[Gpu.Num() / 2] : 0.f;
	const float P25 = Gpu.Num() ? Gpu[Gpu.Num() / 4] : 0.f;
	Wall.Sort();
	const float WallMedian = Wall.Num() ? Wall[Wall.Num() / 2] : 0.f;
	const float P95 = Gpu.Num() ? Gpu[FMath::Min(Gpu.Num() - 1, int32(Gpu.Num() * 0.95f))] : 0.f;
	FIntPoint Size(0, 0);
	if (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport)
	{
		Size = GEngine->GameViewport->Viewport->GetSizeXY();
	}
	const IConsoleVariable* SP = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
	if (bMeasure)
	{
		UE_LOG(LogApex, Display, TEXT("ApexImageLab: RESULT %s %s | gpu mean %.2f p25 %.2f median %.2f p95 %.2f ms | upscaler %.2f | wall median %.2f mean %.2f ms | out %dx%d sp %s | n %d"),
			*Spots[SpotIndex].Name, *Vars[VarIndex].Name, Mean(Gpu), P25, Median, P95, Mean(Upscale), WallMedian, Mean(Wall), Size.X, Size.Y, SP ? *SP->GetString() : TEXT("?"), Gpu.Num());
	}
	for (int32 i = Undo.Num() - 1; i >= 0; --i)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Undo[i].Key))
		{
			Var->Set(*Undo[i].Value, ECVF_SetByConsole);
		}
	}
	Undo.Reset();
}

void UApexImageLab::Pose(float Distance, float NextDistance)
{
	const FSpot& Spot = Spots[SpotIndex];
	auto At = [&](float D, float Lat, float Up)
	{
		const FTransform T = Track->GetRoadTransform(Spot.Road, D, Lat);
		return FTransform(T.GetRotation(), T.GetLocation() + T.GetRotation().GetUpVector() * Up);
	};
	const float Lat = Spot.LatM * 100.f;
	Cars[0]->SetActorTransform(At(Distance, Lat, RideOffset[0]), false, nullptr, ETeleportType::None);
	// Rivals ahead in both lanes, slowly dropping back, so there is relative motion like in a race.
	for (int32 i = 1; i < Cars.Num(); ++i)
	{
		const float Drift = float(LabSettleFrames + LabMeasureFrames - Frame) * (2.f + 0.6f * i);
		const float Ahead = 900.f + 1000.f * float(i - 1) + Drift;
		Cars[i]->SetActorTransform(At(Distance + Ahead, (i % 2 ? 1.f : -1.f) * (330.f + 25.f * i), RideOffset[i]), false, nullptr, ETeleportType::None);
	}
	// The camera is read by the camera manager on the next world tick, so it is placed one step ahead.
	const FTransform Road = At(NextDistance, Lat, 0.f);
	const FVector Loc = At(NextDistance - 560.f, Lat, 215.f).GetLocation();
	const FVector Aim = At(NextDistance + 700.f, Lat, 95.f).GetLocation();
	Cam->SetActorLocationAndRotation(Loc, (Aim - Loc).Rotation());
}

void UApexImageLab::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bActive)
	{
		return;
	}
	UWorld* World = GetWorld();
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!bPrepared)
	{
		const double Waited = FPlatformTime::Seconds() - StartTime;
		if (Waited < 14.0)
		{
			return;   // countdown done, world streamed
		}
#if WITH_EDITOR
		if (GShaderCompilingManager && GShaderCompilingManager->GetNumRemainingJobs() > 0 && Waited < 240.0)
		{
			return;
		}
#endif
		bPrepared = Prepare();
		return;
	}
	const int32 ShotFrame = LabSettleFrames + LabMeasureFrames;
	if (VarIndex < 0 || Frame > ShotFrame + LabTailFrames)
	{
		if (VarIndex >= 0)
		{
			EndRun();
		}
		// All variants at one spot, then the next spot.
		if (++VarIndex >= Vars.Num())
		{
			VarIndex = 0;
			++SpotIndex;
		}
		if (SpotIndex >= Spots.Num())
		{
			UE_LOG(LogApex, Display, TEXT("ApexImageLab: done"));
			bActive = false;
			if (PC)
			{
				PC->ConsoleCommand(TEXT("quit"));
			}
			return;
		}
		StartRun();
	}
	const FSpot& Spot = Spots[SpotIndex];
	const TArray<float>& CD = Track->GetRoad(Spot.Road).ControlDistances;
	const float Goal = (CD.IsValidIndex(Spot.Point) ? CD[Spot.Point] : 0.f) + Spot.OffM * 100.f;
	const float PerFrame = Spot.Kmh / 3.6f * 100.f * LabStep;
	const float D = Goal - PerFrame * float(ShotFrame - Frame);
	Pose(D, D + PerFrame);
	if (PC && PC->GetViewTarget() != Cam)
	{
		PC->SetViewTarget(Cam);
	}
	const double NowS = FPlatformTime::Seconds();
	if (Frame > LabSettleFrames && Frame <= ShotFrame)
	{
		Gpu.Add(float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())));
		Upscale.Add(ApexUpscaler::LastGpuMs());
		Wall.Add(float((NowS - LastWall) * 1000.0));
	}
	LastWall = NowS;
	if (Frame == LabSettleFrames && bProfile && PC)
	{
		UE_LOG(LogApex, Display, TEXT("ApexImageLab: PROFILE %s %s"), *Spot.Name, *Vars[VarIndex].Name);
		PC->ConsoleCommand(TEXT("ProfileGPU"));
	}
	if (Frame == ShotFrame && bShot)
	{
		FString Prefix(TEXT("lab"));
		FParse::Value(FCommandLine::Get(), TEXT("ApexShotPrefix="), Prefix);
		const FString Name = FString::Printf(TEXT("%s_%s_%s_%s.png"), *Prefix, *Track->GetTrackId().ToString(), *Spot.Name, *Vars[VarIndex].Name);
		FScreenshotRequest::RequestScreenshot(Name, /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
	}
	++Frame;
}
