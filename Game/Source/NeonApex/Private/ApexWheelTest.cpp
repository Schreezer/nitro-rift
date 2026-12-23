// NITRO RIFT — wheel close-ups and numbers. Only exists when one of its flags is on the command line:
//
//   -ApexWheelTest[=<step,step,...>]   race map, after GO: drive the player car through scripted wheel states with a camera
//                                      beside one wheel and take consecutive frames of each. Steps:
//                                        rest, <n>kmh (steady speed), ramp (0 to 40 km/h), launch, nitro, brake, stop, lock (handbrake), drift,
//                                        air (jump + landing), reverse, wreck, ai, traffic, side (world-life cars),
//                                        probe (an AI car; every shot hides one more component that touches its wheel and logs it)
//                                      Default: rest,20kmh,60kmh,150kmh,300kmh,launch,brake,lock,drift,air,reverse
//                                      Add @0..@3 to film that wheel in this step (drift@0).
//   -ApexWheelCars=<id,id|all>         repeat the steps for these cars (default: the car of the race)
//   -ApexWheelIndex=<0..3>             wheel to film: 0 FL, 1 FR, 2 RL, 3 RR (default 2)
//   -ApexWheelDist=<cm>                lens distance from the wheel (default 170)
//   -ApexWheelNoShots                  numbers only
//   -ApexWheelCsv=<file>               every frame of every wheel (time, speed, v/r, visual turn rate, slip, blur, steer, height)
//   -ApexWheelLog=<s>                  only the CSV, during a normal race (all cars)
//   -ApexWheelPerf                     with -ApexWheelLog: toggle the spinning rims every 12 frames and log their GPU and render-thread cost
//
// Use -UseFixedTimeStep -FPS=60 (or 30, 120) so consecutive shots are exactly one frame apart however long saving takes.
// Shots: <ApexShotPrefix>_<car>_<step>_<k>.png.
#include "ApexWheelTest.h"

#include "ApexCatalog.h"
#include "ApexRaceGameMode.h"
#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexTypes.h"
#include "ApexVehicle.h"
#include "ApexWheelMotion.h"
#include "ApexWorldLife.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "DynamicRHI.h"
#include "HAL/IConsoleManager.h"
#include "RenderTimer.h"
#include "UnrealClient.h"
#include "UObject/UObjectIterator.h"

namespace
{
	bool Flag(const TCHAR* Name) { return FCString::Stristr(FCommandLine::Get(), Name) != nullptr; }
}

bool UApexWheelTest::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && (Flag(TEXT("-ApexWheelTest")) || Flag(TEXT("-ApexWheelLog")));
}

void UApexWheelTest::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	UApexWheelMotionComponent::bMeasureCost = true;
	const TCHAR* Cmd = FCommandLine::Get();
	bLogOnly = !Flag(TEXT("-ApexWheelTest"));
	bPerf = Flag(TEXT("-ApexWheelPerf"));
	bShots = !Flag(TEXT("-ApexWheelNoShots"));
	Prefix = TEXT("wheel");
	FParse::Value(Cmd, TEXT("ApexShotPrefix="), Prefix);
	FParse::Value(Cmd, TEXT("ApexWheelIndex="), WheelIndex);
	FParse::Value(Cmd, TEXT("ApexWheelDist="), ShotDist);
	WheelIndex = FMath::Clamp(WheelIndex, 0, 3);
	if (!Flag(TEXT("ApexWheelIndex=")))
	{
		WheelIndex = 2;
	}
	FString List;
	if (FParse::Value(Cmd, TEXT("ApexWheelCars="), List, false))
	{
		if (List == TEXT("all"))
		{
			for (const FApexCarSpec& C : ApexCatalog::GetCars())
			{
				Cars.Add(C.Id);
			}
		}
		else
		{
			TArray<FString> Ids;
			List.ParseIntoArray(Ids, TEXT(","));
			for (const FString& Id : Ids)
			{
				Cars.Add(FName(*Id));
			}
		}
	}
	BuildSteps();
	Rows.Add(TEXT("time,step,car,who,wheel,dt,kmh,road_cms,radius_cm,road_rate_dps,visual_rate_dps,slip_ratio,grounded,skid,blur_deg,rim_opacity,swapped,steer_deg,height_cm,throttle,brake,handbrake,drift,nitro"));
}

void UApexWheelTest::BuildSteps()
{
	FString List;
	FParse::Value(FCommandLine::Get(), TEXT("ApexWheelTest="), List, false);
	if (List.IsEmpty())
	{
		List = TEXT("rest,20kmh,60kmh,150kmh,300kmh,launch,brake,lock,drift,air,reverse");
	}
	TArray<FString> Names;
	List.ParseIntoArray(Names, TEXT(","));
	for (const FString& Raw : Names)
	{
		FStep S;
		FString N = Raw, At;
		if (Raw.Split(TEXT("@"), &N, &At))
		{
			S.Wheel = FMath::Clamp(FCString::Atoi(*At), 0, 3);
		}
		S.Name = At.IsEmpty() ? N : N + TEXT("_w") + At;
		S.What = N;
		if (N.EndsWith(TEXT("kmh")))
		{
			S.What = TEXT("steady");
			S.Kmh = FCString::Atof(*N);
		}
		else if (N == TEXT("brake")) { S.Kmh = 160.f; }
		else if (N == TEXT("stop")) { S.Kmh = 60.f; }
		else if (N == TEXT("lock")) { S.Kmh = 90.f; }
		else if (N == TEXT("drift")) { S.Kmh = 150.f; }
		else if (N == TEXT("air")) { S.Kmh = 130.f; }
		else if (N == TEXT("nitro")) { S.Kmh = 120.f; }
		else if (N == TEXT("reverse")) { S.Kmh = -18.f; }
		else if (N == TEXT("wreck")) { S.Kmh = 140.f; }
		Steps.Add(S);
	}
}

void UApexWheelTest::Aim(const FVector& Hub, const FVector& Fwd, const FVector& Out, const FVector& Up, float Radius)
{
	APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0);
	if (!Cam || !PC)
	{
		return;
	}
	// Three-quarter view from just behind the wheel, a little above the hub: spokes, caliper and the contact patch in frame.
	const FVector Eye = Hub + Out * ShotDist * 0.93f - Fwd * ShotDist * 0.36f + Up * Radius * 0.35f;
	Cam->SetActorLocationAndRotation(Eye, FRotationMatrix::MakeFromXZ(Hub - Up * 2.f - Eye, Up).ToQuat());
	Cam->GetCameraComponent()->SetFieldOfView(34.f);
	if (PC->GetViewTarget() != Cam)
	{
		PC->SetViewTarget(Cam);
	}
}

void UApexWheelTest::Shot(int32 Frame)
{
	const FString CarName = Cars.IsValidIndex(CarIndex) ? Cars[CarIndex].ToString() : TEXT("car");
	FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s_%s_%s_%02d.png"), *Prefix, *CarName, *Steps[StepIndex].Name, Frame), false, false);
}

void UApexWheelTest::BeginStep()
{
	StepTime = 0.f;
	StepFrame = 0;
	ShotIndex = 0;
	Subject = nullptr;
	const FStep& S = Steps[StepIndex];
	AApexRaceGameMode* GM = AApexRaceGameMode::Get(GetWorld());
	AApexVehicle* Car = GM ? GM->GetPlayerVehicle() : nullptr;
	AApexTrack* Track = AApexTrack::Get(GetWorld());
	if (!Car || !Track)
	{
		return;
	}
	FTransform T = Track->GetTransformAtDistance(StartDistance, 0.f);
	T.SetLocation(T.GetLocation() + T.GetRotation().GetUpVector() * (4.f - Car->GetGroundLocalZ() + (S.What == TEXT("air") ? 260.f : 0.f)));
	Car->TeleportTo(T, false);
	if (UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Car->GetRootComponent()))
	{
		Body->SetPhysicsLinearVelocity(T.GetRotation().GetForwardVector() * S.Kmh * ApexConst::KmhToCms);
	}
	UE_LOG(LogApex, Display, TEXT("ApexWheelTest: %s, step %s"), *Car->GetSpec().Id.ToString(), *S.Name);
}

void UApexWheelTest::Drive(const FStep& S)
{
	AApexRaceGameMode* GM = AApexRaceGameMode::Get(GetWorld());
	AApexVehicle* Car = GM ? GM->GetPlayerVehicle() : nullptr;
	AApexTrack* Track = AApexTrack::Get(GetWorld());
	UPrimitiveComponent* Body = Car ? Cast<UPrimitiveComponent>(Car->GetRootComponent()) : nullptr;
	if (!Body || !Track)
	{
		return;
	}
	// Keep to the centre line.
	const float D = Track->GetDistanceAlongTrack(Car->GetActorLocation());
	const FTransform Road = Track->GetTransformAtDistance(D + 1500.f, 0.f);
	const FVector To = (Road.GetLocation() - Car->GetActorLocation()).GetSafeNormal();
	float Steer = FMath::Clamp(3.f * (float)FVector::DotProduct(To, Car->GetActorRightVector()), -1.f, 1.f);
	float Throttle = 0.f, Brake = 0.f;
	bool bHand = false, bNitro = false;

	if (S.What == TEXT("steady") || S.What == TEXT("ramp"))
	{
		const float Kmh = S.What == TEXT("ramp") ? 40.f * FMath::Clamp((StepTime - 0.2f) / 1.f, 0.f, 1.f) : S.Kmh;
		Throttle = 0.3f;
		const FVector V = Body->GetPhysicsLinearVelocity();
		const FVector Dir = FVector::VectorPlaneProject(Car->GetActorForwardVector(), Road.GetRotation().GetUpVector()).GetSafeNormal();
		const FVector Up = Road.GetRotation().GetUpVector();
		Body->SetPhysicsLinearVelocity(Dir * Kmh * ApexConst::KmhToCms + Up * FVector::DotProduct(V, Up));
	}
	else if (S.What == TEXT("launch")) { Throttle = StepTime > 0.35f ? 1.f : 0.f; }
	else if (S.What == TEXT("nitro")) { Throttle = 1.f; bNitro = StepTime > 0.5f; if (StepFrame < 3) { Car->AddNitro(1.f); } }
	else if (S.What == TEXT("brake")) { Throttle = StepTime < 0.4f ? 0.5f : 0.f; Brake = StepTime < 0.4f ? 0.f : 1.f; }
	else if (S.What == TEXT("stop")) { Brake = StepTime < 0.3f || Car->GetForwardSpeedKmh() < 4.f ? 0.f : 1.f; }
	else if (S.What == TEXT("lock")) { bHand = StepTime > 0.3f; }
	else if (S.What == TEXT("drift")) { Throttle = 1.f; bHand = StepTime > 0.2f && StepTime < 0.5f; Steer = StepTime > 0.2f ? 1.f : Steer; }
	else if (S.What == TEXT("air")) { Throttle = StepTime < 0.35f ? 1.f : 0.f; Steer = 0.f; }
	else if (S.What == TEXT("reverse")) { Brake = 0.6f; Steer = 0.f; }
	else if (S.What == TEXT("wreck"))
	{
		if (StepTime > 0.3f && !Car->IsWrecked() && StepFrame < 60)
		{
			Car->Wreck(nullptr);
		}
	}
	Car->SetThrottle(Throttle);
	Car->SetBrake(Brake);
	Car->SetSteering(Steer);
	Car->SetHandbrake(bHand);
	Car->SetNitroHeld(bNitro);
}

bool UApexWheelTest::AimAtInstance(const FVector& Near)
{
	float Best = 1.e12f;
	FTransform BestX;
	float R = 33.f;
	for (TActorIterator<AApexWorldLife> It(GetWorld()); It; ++It)
	{
		TInlineComponentArray<UInstancedStaticMeshComponent*> ISMs(*It);
		for (UInstancedStaticMeshComponent* C : ISMs)
		{
			if (!C->GetName().StartsWith(TEXT("LifeCarWheel")) || !C->GetStaticMesh())
			{
				continue;
			}
			for (int32 i = 0; i < C->GetInstanceCount(); i += 4)
			{
				FTransform X;
				if (C->GetInstanceTransform(i, X, true) && X.GetScale3D().X > 0.5f && FVector::DistSquared(X.GetLocation(), Near) < Best)
				{
					Best = FVector::DistSquared(X.GetLocation(), Near);
					BestX = X;
					R = C->GetStaticMesh()->GetBoundingBox().GetExtent().Z;
				}
			}
		}
	}
	if (Best > 1.e11f)
	{
		return false;
	}
	const FQuat Q = BestX.GetRotation();
	Aim(BestX.GetLocation(), Q.GetForwardVector(), -Q.GetRightVector(), FVector::UpVector, R);
	return true;
}

void UApexWheelTest::HideNextAt(const FVector& Hub)
{
	const FBox Near(Hub - FVector(22.f), Hub + FVector(22.f));
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		UPrimitiveComponent* C = *It;
		if (C->GetWorld() != GetWorld() || !C->IsRegistered() || !C->IsVisible() || C->bHiddenInGame || !C->Bounds.GetBox().Intersect(Near) || C->Bounds.SphereRadius > 2000.f)
		{
			continue;
		}
		const UStaticMeshComponent* M = Cast<UStaticMeshComponent>(C);
		UE_LOG(LogApex, Display, TEXT("ApexWheelProbe: shot %d shows %s (%s) mesh %s; hidden from the next one"), ShotIndex, *C->GetName(),
			C->GetOwner() ? *C->GetOwner()->GetName() : TEXT("-"), M && M->GetStaticMesh() ? *M->GetStaticMesh()->GetName() : *C->GetClass()->GetName());
		C->SetVisibility(false);
		return;
	}
}

void UApexWheelTest::Record(const AApexVehicle* Car, const TCHAR* Who, float Dt)
{
	const UApexWheelMotionComponent* M = Car ? Car->GetWheelMotion() : nullptr;
	if (!M || Dt <= 0.f)
	{
		return;
	}
	const FString Step = Steps.IsValidIndex(StepIndex) && !bLogOnly ? Steps[StepIndex].Name : TEXT("race");
	for (int32 i = 0; i < M->Num() && i < 4; ++i)
	{
		const FApexWheelSpin& W = M->Get(i);
		// The turn rate actually shown: measured from the angle the wheel was drawn at, not from the speed we asked for.
		const FString Key = FString::Printf(TEXT("%s%d"), *Car->GetName(), i);
		const float* Last = LastAngle.Find(Key);
		float Visual = 0.f;
		if (Last)
		{
			const float Expect = FMath::RadiansToDegrees(W.Omega) * Dt;
			const float Step360 = W.AngleDeg - *Last;
			Visual = (Step360 + 360.f * FMath::RoundToFloat((Expect - Step360) / 360.f)) / Dt;
		}
		LastAngle.Add(Key, W.AngleDeg);
		const TTuple<float, float> Pose = Car->GetWheelPose(i);
		Rows.Add(FString::Printf(TEXT("%.4f,%s,%s,%s,%d,%.5f,%.2f,%.1f,%.2f,%.1f,%.1f,%.3f,%d,%d,%.2f,%.2f,%d,%.2f,%.2f,%.2f,%.2f,%d,%d,%d"), Clock, *Step, *Car->GetSpec().Id.ToString(), Who, i,
			Dt, Car->GetForwardSpeedKmh(), W.GroundSpeed, W.Radius, FMath::RadiansToDegrees(W.GroundSpeed / W.Radius), Visual, M->GetSlipRatio(i),
			W.bGrounded ? 1 : 0, Car->IsWheelSkidding(i) ? 1 : 0, W.BlurDeg, W.RimOpacity, W.bSwapped ? 1 : 0, Pose.Get<0>(), Pose.Get<1>(), Car->GetThrottle(),
			Car->GetBrake(), Car->IsHandbrakeOn() ? 1 : 0, Car->GetDriftDirection() != 0.f ? 1 : 0, Car->GetNitroTier() != EApexNitroTier::Off ? 1 : 0));
	}
}

void UApexWheelTest::TickStep(float Dt)
{
	AApexRaceGameMode* GM = AApexRaceGameMode::Get(GetWorld());
	AApexVehicle* Car = GM ? GM->GetPlayerVehicle() : nullptr;
	if (!Car)
	{
		return;
	}
	const FStep& S = Steps[StepIndex];
	StepTime += Dt;
	++StepFrame;
	Drive(S);

	// Which frames to keep: consecutive ones, once the state has settled (or right across the change).
	float From = 0.75f;
	int32 Count = 3, Stride = 1;
	bool bOther = false;
	const int32 Film = S.Wheel >= 0 ? S.Wheel : WheelIndex;
	if (S.What == TEXT("launch")) { From = 0.38f; Count = 8; Stride = 4; }
	else if (S.What == TEXT("ramp")) { From = 0.3f; Count = 24; Stride = 2; }
	else if (S.What == TEXT("nitro")) { From = 0.48f; Count = 6; Stride = 4; }
	else if (S.What == TEXT("brake")) { From = 0.55f; Count = 4; Stride = 4; }
	else if (S.What == TEXT("stop")) { From = 0.6f; Count = 6; Stride = 8; }
	else if (S.What == TEXT("lock")) { From = 0.28f; Count = 6; Stride = 4; }
	else if (S.What == TEXT("drift")) { From = 0.3f; Count = 8; Stride = 5; }
	else if (S.What == TEXT("air")) { From = 0.2f; Count = 14; Stride = 4; }
	else if (S.What == TEXT("wreck")) { From = 0.35f; Count = 10; Stride = 12; }
	else if (S.What == TEXT("ai") || S.What == TEXT("traffic") || S.What == TEXT("side") || S.What == TEXT("probe")) { From = 0.5f; Count = S.What == TEXT("probe") ? 16 : 9; Stride = 1; bOther = true; }

	if (S.What == TEXT("ai") || S.What == TEXT("probe"))
	{
		if (!Subject.IsValid())
		{
			float Best = 0.f;
			FString Id;   // -ApexWheelProbe=<car id>: that AI car instead of the fastest one
			FParse::Value(FCommandLine::Get(), TEXT("ApexWheelProbe="), Id);
			for (AApexVehicle* V : GM->GetVehicles())
			{
				if (V && V != Car && !V->IsWrecked() && V->GetSpeedKmh() > Best && (Id.IsEmpty() || V->GetSpec().Id == FName(*Id)))
				{
					Best = V->GetSpeedKmh();
					Subject = V;
				}
			}
		}
		if (const AApexVehicle* V = Cast<AApexVehicle>(Subject.Get()))
		{
			const FTransform X = V->GetActorTransform();
			const FVector Hub = X.TransformPosition(V->GetWheelHubLocal(Film));
			Aim(Hub, X.GetUnitAxis(EAxis::X), X.GetUnitAxis(EAxis::Y) * ((Film % 2) == 0 ? -1.f : 1.f), X.GetUnitAxis(EAxis::Z), 35.f);
			Record(V, TEXT("ai"), Dt);
			if (S.What == TEXT("probe") && StepTime >= From)
			{
				HideNextAt(Hub);
			}
		}
	}
	else if (S.What == TEXT("traffic"))
	{
		if (!Subject.IsValid())
		{
			float Best = 1.e12f;
			for (TActorIterator<AApexTrafficCar> It(GetWorld()); It; ++It)
			{
				if (It->IsActiveTraffic() && !It->IsSmashed() && FVector::DistSquared(It->GetActorLocation(), Car->GetActorLocation()) < Best)
				{
					Best = FVector::DistSquared(It->GetActorLocation(), Car->GetActorLocation());
					Subject = *It;
				}
			}
		}
		if (const AApexTrafficCar* V = Cast<AApexTrafficCar>(Subject.Get()))
		{
			const FTransform X = V->GetActorTransform();
			const FVector E = V->GetHalfExtent();
			const float Radius = 33.f;
			const FVector Hub = X.TransformPosition(FVector(-E.X * 0.64f, -E.Y, -E.Z + Radius));
			Aim(Hub, X.GetUnitAxis(EAxis::X), -X.GetUnitAxis(EAxis::Y), X.GetUnitAxis(EAxis::Z), Radius);
		}
	}
	else if (S.What == TEXT("side"))
	{
		AimAtInstance(Car->GetActorLocation());
	}
	else
	{
		const FTransform X = Car->GetActorTransform();
		const FVector Hub = X.TransformPosition(Car->GetWheelHubLocal(Film));
		Aim(Hub, X.GetUnitAxis(EAxis::X), X.GetUnitAxis(EAxis::Y) * ((Film % 2) == 0 ? -1.f : 1.f), X.GetUnitAxis(EAxis::Z), 35.f);
		Record(Car, TEXT("player"), Dt);
	}

	const int32 Since = StepFrame - FMath::CeilToInt(From / FMath::Max(Dt, 0.001f));
	if (Since >= 0 && ShotIndex < Count && Since >= ShotIndex * Stride)
	{
		if (bShots)
		{
			Shot(ShotIndex);
		}
		++ShotIndex;
	}
	const float End = S.What == TEXT("air") ? 1.6f : S.What == TEXT("wreck") ? 2.6f : S.What == TEXT("stop") ? 2.6f : bOther ? 0.9f : 1.3f;
	if (StepTime >= End && ShotIndex >= Count)
	{
		if (++StepIndex >= Steps.Num())
		{
			StepIndex = 0;
			if (++CarIndex >= Cars.Num())
			{
				Finish();
				return;
			}
			const int32 C = ApexCatalog::FindCarIndex(Cars[CarIndex]);
			if (C != INDEX_NONE)
			{
				Car->SetupFromSpec(ApexCatalog::GetCar(C), ApexCatalog::GetCar(C).DefaultPaint, true);
			}
		}
		BeginStep();
	}
}

void UApexWheelTest::Finish()
{
	if (bDone)
	{
		return;
	}
	bDone = true;
	if (bPerf)
	{
		// Each "on" block against the mean of the "off" blocks around it; the median difference is the cost.
		auto Cost = [](const TArray<float>* B)
		{
			TArray<float> D;
			for (int32 i = 1; i < B[1].Num() && i < B[0].Num(); ++i) { D.Add(B[1][i] - 0.5f * (B[0][i - 1] + B[0][i])); }
			D.Sort();
			return D.Num() ? FVector(D[D.Num() / 2], D[D.Num() / 4], D[D.Num() * 3 / 4]) : FVector::ZeroVector;
		};
		const FVector G = Cost(BlockGpu), R = Cost(BlockRender);
		BlockGpu[0].Sort();
		UE_LOG(LogApex, Display, TEXT("ApexWheelPerf: spinning rims cost GPU %+.2f ms (quartiles %+.2f..%+.2f), render thread %+.2f ms (%+.2f..%+.2f), %d pairs, GPU without them %.1f ms"),
			G.X, G.Y, G.Z, R.X, R.Y, R.Z, BlockGpu[1].Num(), BlockGpu[0].Num() ? BlockGpu[0][BlockGpu[0].Num() / 2] : 0.f);
	}
	FString Path;
	if (FParse::Value(FCommandLine::Get(), TEXT("ApexWheelCsv="), Path))
	{
		FFileHelper::SaveStringArrayToFile(Rows, *Path);
	}
	UE_LOG(LogApex, Display, TEXT("ApexWheelTest: done, %d rows; wheel update %.1f us per car (%lld updates)"), Rows.Num(),
		UApexWheelMotionComponent::CostSeconds * 1.e6 / FMath::Max<int64>(1, UApexWheelMotionComponent::CostCalls), UApexWheelMotionComponent::CostCalls);
	if (!bLogOnly)
	{
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0))
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
	}
}

void UApexWheelTest::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	AApexRaceGameMode* GM = AApexRaceGameMode::Get(GetWorld());
	if (bDone || !GM || !GM->HasRaceStarted() || DeltaTime <= 0.f)
	{
		return;
	}
	Clock += DeltaTime;
	if (bLogOnly)
	{
		if (bPerf)
		{
			constexpr int32 Block = 12, Skip = 5;   // GPU times arrive a few frames late
			const bool bOn = ((PerfFrame / Block) % 2) == 0;
			if (PerfFrame % Block == 0)
			{
				if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(TEXT("apex.Wheel.Blur"))) { C->Set(bOn ? 1 : 0, ECVF_SetByConsole); }
				PerfGpu.Reset();
				PerfRender.Reset();
			}
			if (PerfFrame % Block >= Skip)
			{
				PerfGpu.Add(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
				PerfRender.Add(FPlatformTime::ToMilliseconds(GRenderThreadTime));
			}
			if (PerfFrame % Block == Block - 1)
			{
				PerfGpu.Sort();
				PerfRender.Sort();
				BlockGpu[bOn].Add(PerfGpu[PerfGpu.Num() / 2]);
				BlockRender[bOn].Add(PerfRender[PerfRender.Num() / 2]);
			}
			++PerfFrame;
		}
		for (AApexVehicle* V : GM->GetVehicles())
		{
			Record(V, V == GM->GetPlayerVehicle() ? TEXT("player") : TEXT("ai"), DeltaTime);
		}
		float For = 60.f;
		FParse::Value(FCommandLine::Get(), TEXT("ApexWheelLog="), For);
		if (Clock > For)
		{
			Finish();
		}
		return;
	}
	if (StepIndex < 0)
	{
		if (Clock < 1.0)
		{
			return;
		}
		APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0);
		AApexTrack* Track = AApexTrack::Get(GetWorld());
		AApexVehicle* Car = GM->GetPlayerVehicle();
		if (!PC || !Track || !Car)
		{
			return;
		}
		PC->SetActorTickEnabled(false);     // the script holds the controls
		if (AHUD* HUD = PC->GetHUD())
		{
			HUD->bShowHUD = false;
		}
		Cam = GetWorld()->SpawnActor<ACameraActor>();
		Cam->GetCameraComponent()->bConstrainAspectRatio = false;
		if (Cars.Num() == 0)
		{
			Cars.Add(Car->GetSpec().Id);
		}
		else
		{
			const int32 C = ApexCatalog::FindCarIndex(Cars[0]);
			if (C != INDEX_NONE)
			{
				Car->SetupFromSpec(ApexCatalog::GetCar(C), ApexCatalog::GetCar(C).DefaultPaint, true);
			}
		}
		// A straight, open stretch: 200 m within 3 degrees and no jump or tunnel near it.
		const float Lap = Track->GetLapLength();
		StartDistance = 2000.f;
		for (float D = 2000.f; D < Lap - 30000.f; D += 1000.f)
		{
			const FVector A = Track->GetTransformAtDistance(D).GetUnitAxis(EAxis::X);
			bool bOk = !Track->IsJumpAhead(D, 30000.f) && !Track->IsInJumpGap(D);
			for (float E = 0.f; E <= 20000.f && bOk; E += 2000.f)
			{
				const FTransform T = Track->GetTransformAtDistance(D + E);
				bOk = FVector::DotProduct(T.GetUnitAxis(EAxis::X), A) > 0.9986f && T.GetUnitAxis(EAxis::Z).Z > 0.997f && Track->GetCeilingHeight(D + E) <= 0.f;
			}
			if (bOk)
			{
				StartDistance = D;
				break;
			}
		}
		FParse::Value(FCommandLine::Get(), TEXT("ApexWheelAt="), StartDistance);
		UE_LOG(LogApex, Display, TEXT("ApexWheelTest: straight at %.0f m"), StartDistance / 100.f);
		StepIndex = 0;
		BeginStep();
		return;
	}
	TickStep(DeltaTime);
}
