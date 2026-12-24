// NITRO RIFT — scripted driving for test runs. The same inputs at the same metre of road, every run: steering steps, launches,
// drifts, nitro, bumps into civilian cars and wrecks, with every frame of car and camera written to a CSV.
//
//   -ApexDrive=<script>  [-ApexDriveCsv=<file>]      with -ApexQuickRace, without -ApexAutoplay
//
// Script, one command per line, '#' comments. Commands without a duration run at once, in order, from the green light on:
//   at <metres> <km/h> [lane cm]            put the car there (negative metres: from the longest straight's start)
//   traffic <ahead m> <lane cm> <km/h>      a civilian car, cruising, relative to the player
//   rival <ahead m> <lane cm> <km/h>        the first AI car, relative to the player
//   wreck | wreckrival                      wreck the player / that AI car
//   feel <ai|keys|stick>                    steering response (default keys)
//   camera                                  next camera
//   warm <0|1>                              WarmUpEffects off / on
//   shot <name>                             screenshot <prefix>_<name>
//   seq <name> <frames>                     that many consecutive frames, <prefix>_<name>_<nnn> (use -UseFixedTimeStep -FPS=60)
//   quit                                    end the run
//   <seconds> [label=<text>] [thr=] [steer=] [brk=] [hand=0|1] [nitro=0|1] [hold=<km/h>]      drive for that long
#include "ApexDriveTest.h"

#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexTypes.h"
#include "ApexVehicle.h"
#include "ApexVehicleFXComponent.h"
#include "ApexWheelMotion.h"

#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"

namespace ApexDriveTest
{
	namespace
	{
		FString ScriptFile, CsvFile, Prefix;
		TArray<FString> Lines;
		TArray<FString> Rows;
		int32 Next = 0;
		float Left = 0.f, Clock = 0.f, SinceFlush = 0.f;
		float Thr = 0.f, Steer = 0.f, Brk = 0.f, Hold = -1.f;
		bool bHand = false, bNitro = false, bLoaded = false, bDone = false;
		FString Label = TEXT("start");
		float StraightStart = -1.f;
		TWeakObjectPtr<AApexVehicle> Rival;
		FString SeqName;
		int32 SeqLeft = 0, SeqIndex = 0;

		void Load()
		{
			bLoaded = true;
			FFileHelper::LoadFileToStringArray(Lines, *ScriptFile);
			if (!FParse::Value(FCommandLine::Get(), TEXT("ApexDriveCsv="), CsvFile)) { CsvFile = ScriptFile + TEXT(".csv"); }
			if (!FParse::Value(FCommandLine::Get(), TEXT("ApexShotPrefix="), Prefix)) { Prefix = TEXT("drive"); }
			Rows.Add(TEXT("t,dt,label,kmh,steer_in,steer,yawrate,slip,lat_cms,vz,roll,pitch,ground,airborne,wrecked,x,y,z,cam_x,cam_y,cam_z,cam_yaw,cam_pitch,cam_roll,fov,car_sx,car_sy,slip_rl,max_yaw"));
			UE_LOG(LogApex, Log, TEXT("ApexDrive: %d lines from %s"), Lines.Num(), *ScriptFile);
		}

		/** Start of the longest nearly straight, level stretch of the lap without ramps or pads. */
		float FindStraight(const AApexTrack& Track)
		{
			const float Lap = Track.GetLapLength();
			float Best = 0.f, BestLen = 0.f, From = 0.f;
			FVector D0 = Track.GetTransformAtDistance(0.f).GetRotation().GetForwardVector();
			for (float D = 0.f; D < Lap; D += 1000.f)
			{
				const FVector Dir = Track.GetTransformAtDistance(D).GetRotation().GetForwardVector();
				bool bFeature = false;   // no ramps, gaps or boost pads on the test stretch
				for (const FApexTrackFeature& F : Track.GetFeatures())
				{
					bFeature |= F.Road == 0 && D > F.Distance - F.Length - 1000.f && D < F.Distance + F.Gap + F.LandingLength + 3000.f;
				}
				if (bFeature || FVector::DotProduct(Dir, D0) < 0.9994f || FMath::Abs(Dir.Z) > 0.03f)
				{
					From = D;
					D0 = Dir;
				}
				else if (D - From > BestLen)
				{
					BestLen = D - From;
					Best = From;
				}
			}
			UE_LOG(LogApex, Log, TEXT("ApexDrive: longest straight %.0f m from %.0f m"), BestLen / 100.f, Best / 100.f);
			return Best;
		}

		AApexVehicle* FindRival(UWorld* World)
		{
			if (!Rival.IsValid())
			{
				for (TActorIterator<AApexVehicle> It(World); It; ++It)
				{
					if (!It->IsPlayerCar()) { Rival = *It; break; }
				}
			}
			return Rival.Get();
		}

		void Place(AApexVehicle& Car, const AApexTrack& Track, float D, float Lane, float Kmh)
		{
			FTransform T = Track.GetTransformAtDistance(D, Lane);
			T.SetLocation(T.GetLocation() + T.GetRotation().GetUpVector() * (5.f - Car.GetGroundLocalZ()));
			Car.TeleportTo(T);
			Car.GetBody()->SetPhysicsLinearVelocity(T.GetRotation().GetForwardVector() * Kmh * ApexConst::KmhToCms);
		}

		/** False when the command was a stretch of driving: time has to pass now. */
		bool Command(AApexVehicle& Car, const FString& Line)
		{
			TArray<FString> W;
			Line.ParseIntoArrayWS(W);
			if (W.Num() == 0 || W[0].StartsWith(TEXT("#"))) { return true; }
			UWorld* World = Car.GetWorld();
			AApexTrack* Track = AApexTrack::Get(&Car);
			auto Num = [&W](int32 i, float Default) { return W.IsValidIndex(i) ? FCString::Atof(*W[i]) : Default; };
			const FString& Cmd = W[0];
			if (Cmd == TEXT("at") && Track)
			{
				float D = Num(1, 0.f) * 100.f;
				if (D < 0.f)
				{
					if (StraightStart < 0.f) { StraightStart = FindStraight(*Track); }
					D = StraightStart - D;
				}
				Place(Car, *Track, D, Num(3, 0.f), Num(2, 0.f));
			}
			else if (Cmd == TEXT("traffic") && Track)
			{
				const float D = Track->GetDistanceAlongTrack(Car.GetActorLocation()) + Num(1, 20.f) * 100.f;
				AApexTrafficCar* T = World->SpawnActor<AApexTrafficCar>(AApexTrafficCar::StaticClass(), FTransform(Track->GetTransformAtDistance(D).GetLocation() + FVector(0.f, 0.f, 5000.f)));
				if (T)
				{
					T->InitTraffic(nullptr, Track);
					T->Configure(EApexTrafficVariant::Sedan, FLinearColor(0.5f, 0.5f, 0.52f));
					T->PlaceOnTrack(D, Num(2, 0.f), Num(3, 60.f));
				}
			}
			else if (Cmd == TEXT("rival") && Track)
			{
				if (AApexVehicle* R = FindRival(World))
				{
					Place(*R, *Track, Track->GetDistanceAlongTrack(Car.GetActorLocation()) + Num(1, 20.f) * 100.f, Num(2, 0.f), Num(3, 100.f));
				}
			}
			else if (Cmd == TEXT("wreck")) { Car.Wreck(nullptr); }
			else if (Cmd == TEXT("wreckrival")) { if (AApexVehicle* R = FindRival(World)) { R->Wreck(&Car); } }
			else if (Cmd == TEXT("camera")) { Car.CycleCamera(); }
			else if (Cmd == TEXT("warm")) { if (UApexVehicleFXComponent* FX = Car.GetFX()) { FX->WarmUpEffects(Num(1, 1.f) > 0.f); } }
			else if (Cmd == TEXT("feel"))
			{
				const FString Which = W.IsValidIndex(1) ? W[1] : TEXT("keys");
				Car.ForceSteerFeel(Which == TEXT("ai") ? EApexSteerFeel::Ai : (Which == TEXT("stick") ? EApexSteerFeel::Stick : EApexSteerFeel::Keys));
			}
			else if (Cmd == TEXT("shot"))
			{
				FScreenshotRequest::RequestScreenshot(Prefix + TEXT("_") + (W.IsValidIndex(1) ? W[1] : TEXT("shot")), true, false);
			}
			else if (Cmd == TEXT("seq"))
			{
				SeqName = W.IsValidIndex(1) ? W[1] : TEXT("seq");
				SeqLeft = (int32)Num(2, 6.f);
				SeqIndex = 0;
			}
			else if (Cmd == TEXT("quit"))
			{
				bDone = true;
				FFileHelper::SaveStringArrayToFile(Rows, *CsvFile);
				FPlatformMisc::RequestExit(false);
				return false;
			}
			else if (FChar::IsDigit(Cmd[0]) || Cmd[0] == TEXT('.'))
			{
				Left += FCString::Atof(*Cmd);
				Thr = Steer = Brk = 0.f;
				Hold = -1.f;
				bHand = bNitro = false;
				for (int32 i = 1; i < W.Num(); ++i)
				{
					FString Key, Text;
					if (!W[i].Split(TEXT("="), &Key, &Text)) { continue; }
					const float V = FCString::Atof(*Text);
					if (Key == TEXT("thr")) { Thr = V; }
					else if (Key == TEXT("steer")) { Steer = V; }
					else if (Key == TEXT("brk")) { Brk = V; }
					else if (Key == TEXT("hold")) { Hold = V; }
					else if (Key == TEXT("hand")) { bHand = V > 0.f; }
					else if (Key == TEXT("nitro")) { bNitro = V > 0.f; }
					else if (Key == TEXT("label")) { Label = Text; }
				}
				return false;
			}
			else
			{
				UE_LOG(LogApex, Warning, TEXT("ApexDrive: ? %s"), *Line);
			}
			return true;
		}

		void Record(AApexVehicle& Car, float Dt)
		{
			const FTransform X = Car.GetActorTransform();
			const FVector V = Car.GetVelocity();
			const FVector VL = X.InverseTransformVectorNoScale(V);
			const FRotator R = X.Rotator();
			const float Yaw = (float)FVector::DotProduct(Car.GetBody()->GetPhysicsAngularVelocityInDegrees(), X.GetUnitAxis(EAxis::Z));
			const float Slip = V.Size() > 200.f ? FMath::RadiansToDegrees(FMath::Atan2((float)VL.Y, (float)VL.X)) : 0.f;
			FVector C = FVector::ZeroVector;
			FRotator CR = FRotator::ZeroRotator;
			float Fov = 0.f, Sx = 0.f, Sy = 0.f;
			if (const UCameraComponent* Cam = Car.GetCamera())
			{
				C = Cam->GetComponentLocation();
				CR = Cam->GetComponentRotation();
				Fov = Cam->FieldOfView;
				const FVector P = Cam->GetComponentTransform().InverseTransformPositionNoScale(X.GetLocation());
				const float T = FMath::Tan(FMath::DegreesToRadians(Fov * 0.5f));
				if (P.X > 1.f) { Sx = (float)(P.Y / P.X) / T * 960.f; Sy = (float)(-P.Z / P.X) / T * 960.f; }   // pixels of a 1920 frame from its centre
			}
			const FVector L = X.GetLocation();
			Rows.Add(FString::Printf(TEXT("%.4f,%.5f,%s,%.2f,%.3f,%.4f,%.3f,%.3f,%.1f,%.1f,%.2f,%.2f,%d,%d,%d,%.1f,%.1f,%.1f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f,%.3f,%.2f"),
				Clock, Dt, *Label, Car.GetSpeedKmh(), Steer, Car.GetSteering(), Yaw, Slip, VL.Y, V.Z, R.Roll, R.Pitch, Car.GetNumWheelsOnGround(),
				Car.IsAirborne() ? 1 : 0, Car.IsWrecked() ? 1 : 0, L.X, L.Y, L.Z, C.X, C.Y, C.Z, CR.Yaw, CR.Pitch, CR.Roll, Fov, Sx, Sy,
				Car.GetWheelMotion() ? Car.GetWheelMotion()->GetSlipRatio(2) : 0.f, FMath::RadiansToDegrees(Car.GetMaxYawRateRad())));
		}
	}

	bool IsOn()
	{
		static const bool b = FParse::Value(FCommandLine::Get(), TEXT("ApexDrive="), ScriptFile);
		return b;
	}

	void Tick(AApexVehicle& Car, float Dt)
	{
		if (!bLoaded)
		{
			Load();
			Car.ForceSteerFeel(EApexSteerFeel::Keys);
		}
		// GetBrake is 0 while the input is off, IsHandbrakeOn likewise: SetInputEnabled(true) is the green light.
		Car.SetHandbrake(true);
		const bool bGo = Car.IsHandbrakeOn();
		Car.SetHandbrake(false);
		if (!bGo && Clock <= 0.f)
		{
			return;
		}
		if (bDone)
		{
			return;
		}
		Clock += Dt;
		Left -= Dt;
		while (Left <= 0.f && Next < Lines.Num() && Command(Car, Lines[Next++])) {}
		Car.SetThrottle(Thr);
		Car.SetSteering(Steer);
		Car.SetBrake(Brk);
		Car.SetHandbrake(bHand);
		Car.SetNitroHeld(bNitro);
		if (Hold >= 0.f && !Car.IsWrecked())
		{
			const FVector V = Car.GetVelocity();
			const FVector H(V.X, V.Y, 0.f);
			if (H.Size() > 100.f)
			{
				const FVector N = H * (Hold * ApexConst::KmhToCms / H.Size());
				Car.GetBody()->SetPhysicsLinearVelocity(FVector(N.X, N.Y, V.Z));
			}
		}
		if (SeqLeft > 0)
		{
			--SeqLeft;
			FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s_%s_%03d"), *Prefix, *SeqName, SeqIndex++), true, false);
		}
		Record(Car, Dt);
		SinceFlush += Dt;
		if (SinceFlush > 5.f)
		{
			SinceFlush = 0.f;
			FFileHelper::SaveStringArrayToFile(Rows, *CsvFile);
		}
	}
}
