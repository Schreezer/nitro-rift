// NITRO RIFT — scripted driving for test runs. The same inputs at the same metre of road, every run: steering steps, launches,
// drifts, nitro, bumps into civilian cars and wrecks, with every frame of car and camera written to a CSV.
//
//   -ApexDrive=<script>  [-ApexDriveCsv=<file>]      with -ApexQuickRace, without -ApexAutoplay
//   -ApexDriveHitch with -UseFixedTimeStep repeats four 33 ms frames then one 55 ms frame.
//
// Script, one command per line, '#' comments. Commands without a duration run at once, in order, from the green light on:
//   at <metres> <km/h> [lane cm] [height cm] [bank deg]  put the car there (negative metres: from longest straight's start)
//                                           optional height/bank is a controlled synthetic airborne case
//   traffic <ahead m> <lane cm> <km/h> [0|1|2]   a civilian car (van, box truck), cruising, relative to the player
//   rival <ahead m> <lane cm> <km/h>        the first AI car, relative to the player
//   wreck | wreckrival                      wreck the player / that AI car
//   feel <ai|keys|stick>                    steering response (default keys)
//   key <Key> <down|up>                    inject a player-controller event; use player=1 to retain controller input on timed lines
//   camera                                  next camera
//   warm <0|1>                              WarmUpEffects off / on
//   shot <name>                             screenshot <prefix>_<name>
//   seq <name> <frames>                     that many consecutive frames, <prefix>_<name>_<nnn> (use -UseFixedTimeStep -FPS=60)
//   throw <0..13>                           puts the car into one of the torture states (0 = on its roof at 290 km/h) where it is
//   cmd <console command>                   e.g. cmd apex.Car.LensGuard 0
//   quit                                    end the run
//   human <seconds|race> [skill 0..1]       a person at the keyboard drives: keys that are down or up, 0.15-0.3 s late, on a line that
//                                           wanders. "race" = to the flag, then the result of every car, then quit
//   torture                                 throws all eight cars into every state a race can leave a car in, all round the lap, and
//                                           counts the seconds until each is driving again (-ApexSetPieceLog logs the recoveries)
//   <seconds> [label=<text>] [thr=] [steer=] [brk=] [roll=] [hand=0|1] [nitro=0|1] [hold=<km/h>]      drive for that long
#include "ApexDriveTest.h"

#include "GameFramework/PlayerController.h"
#include "InputKeyEventArgs.h"
#include "Misc/CoreDelegates.h"
#include "ApexRaceGameMode.h"
#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexTrafficManager.h"
#include "ApexTypes.h"
#include "ApexVehicle.h"
#include "ApexVehicleFXComponent.h"
#include "ApexWheelMotion.h"

#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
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
		float Thr = 0.f, Steer = 0.f, Brk = 0.f, AirRoll = 0.f, Hold = -1.f;
		bool bPlayerInput = false, bHand = false, bNitro = false, bLoaded = false, bDone = false;
		FString Label = TEXT("start");
		float StraightStart = -1.f;
		TWeakObjectPtr<AApexVehicle> Rival;
		FString SeqName;
		int32 SeqLeft = 0, SeqIndex = 0;
		uint32 Frame = 0;
		uint64 ShotFrame = 0;     // one screenshot request a frame: a second one would replace the first

		void Load()
		{
			bLoaded = true;
			// Actor ticks have a scoped time context. Set the next engine step at
			// the frame boundary so Chaos and gameplay see the same elapsed time.
			if (FParse::Param(FCommandLine::Get(), TEXT("UseFixedTimeStep"))
				&& FParse::Param(FCommandLine::Get(), TEXT("ApexDriveHitch")))
			{
				FCoreDelegates::OnEndFrame.AddLambda([]()
				{
					static uint32 Step = 0;
					FApp::SetUseFixedTimeStep(true);
					FApp::SetFixedDeltaTime(++Step % 5 == 0 ? 0.055 : 0.033);
				});
			}
			FFileHelper::LoadFileToStringArray(Lines, *ScriptFile);
			if (!FParse::Value(FCommandLine::Get(), TEXT("ApexDriveCsv="), CsvFile)) { CsvFile = ScriptFile + TEXT(".csv"); }
			if (!FParse::Value(FCommandLine::Get(), TEXT("ApexShotPrefix="), Prefix)) { Prefix = TEXT("drive"); }
			Rows.Add(TEXT("t,dt,label,kmh,steer_in,steer,yawrate,slip,lat_cms,vz,roll,pitch,ground,airborne,wrecked,x,y,z,cam_x,cam_y,cam_z,cam_yaw,cam_pitch,cam_roll,fov,car_sx,car_sy,slip_rl,max_yaw,roll_in,roll_rate,pitch_rate,heading"));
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

		void Place(AApexVehicle& Car, const AApexTrack& Track, float D, float Lane, float Kmh, float Height = 0.f, float Bank = 0.f)
		{
			FTransform T = Track.GetTransformAtDistance(D, Lane);
			const FQuat Road = T.GetRotation();
			T.SetLocation(T.GetLocation() + Road.GetUpVector() * (5.f - Car.GetGroundLocalZ() + Height));
			if (!FMath::IsNearlyZero(Bank)) { T.SetRotation(Road * FRotator(0.f, 0.f, Bank).Quaternion()); }
			Car.TeleportTo(T);
			Car.GetBody()->SetPhysicsLinearVelocity(Road.GetForwardVector() * Kmh * ApexConst::KmhToCms);
		}

		// ------------------------------------------------------------------------------------------- a person at the keyboard
		struct FHuman
		{
			bool bOn = false, bRace = false;
			float Skill = 0.5f, Left = 0.f;
			float Delay[64] = {};            // demanded steer, one per tick, read back Reaction seconds late
			float PlanDelay[64] = {};
			int32 Head = 0;
			float Acc = 0.f, KeyAge = 1.f, Decide = 0.f, DodgeWant = 1.e6f, HandTimer = 0.f, DriftRest = 0.f, NitroOff = 0.f;
			int32 Key = 0;
			bool bBrake = false, bBoost = false;
			float T = 0.f, Slow = 0.f, Air = 0.f, Metres = 0.f, FinishedFor = 0.f, WorstLat = 0.f;
			FRandomStream Rand;
		} Human;

		void DriveHuman(AApexVehicle& Car, const AApexTrack& Track, float Dt)
		{
			FHuman& H = Human;
			H.T += Dt;
			const float Lap = Track.GetLapLength();
			auto Wrap = [Lap](float D) { const float R = FMath::Fmod(D, Lap); return R < 0.f ? R + Lap : R; };
			auto Noise = [&H](float Rate, float Phase) { return 0.6f * FMath::Sin(H.T * Rate + Phase) + 0.4f * FMath::Sin(H.T * Rate * 2.3f + Phase * 1.7f); };
			const FTransform X = Car.GetActorTransform();
			const float V = FMath::Max((float)Car.GetVelocity().Size(), 1.f);
			const float D = Track.GetDistanceAlongTrack(X.GetLocation());
			const float Lat = Track.GetLateralOffset(X.GetLocation());
			const float Miss = 1.f - H.Skill;

			// Sees somebody in the way a little late, picks a side.
			H.Decide -= Dt;
			if (H.Decide <= 0.f)
			{
				H.Decide = 0.25f + 0.2f * Miss;
				H.DodgeWant = 1.e6f;
				float Nearest = V * (1.1f + 0.6f * H.Skill) + 800.f;
				auto Look = [&](const AActor* A)
				{
					const FVector L = X.InverseTransformPositionNoScale(A->GetActorLocation());
					const float Closing = (float)(X.InverseTransformVectorNoScale(Car.GetVelocity() - A->GetVelocity()).X);
					if (L.X > 200.0 && L.X < Nearest && FMath::Abs(L.Y) < 260.0 && Closing > 100.f)
					{
						Nearest = (float)L.X;
						const float Theirs = Track.GetLateralOffset(A->GetActorLocation());
						const float Room = Track.GetWidthAtDistance(D) * 0.5f - 250.f;
						float Side = L.Y >= 0.0 ? -1.f : 1.f;
						if (FMath::Abs(Theirs + Side * 330.f) > Room) { Side = -Side; }
						H.DodgeWant = Theirs + Side * 330.f;
					}
				};
				for (TActorIterator<AApexVehicle> It(Car.GetWorld()); It; ++It) { if (*It != &Car && !It->IsWrecked()) { Look(*It); } }
				for (TActorIterator<AApexTrafficCar> It(Car.GetWorld()); It; ++It) { if (It->IsActiveTraffic() && !It->IsSmashed()) { Look(*It); } }
			}

			// Steers by where the car is going and where it is on the road, and leads the bend a little; the wander is a person's.
			const float Lead = Wrap(D + V * 0.3f);
			const float Half = Track.GetWidthAtDistance(Lead) * 0.5f;
			float Line = Track.GetRacingLineOffset(Wrap(D + V * 0.7f)) * (0.35f + 0.5f * H.Skill) + Noise(0.55f, 1.f) * (120.f + 190.f * Miss);
			const bool bDodge = FMath::Abs(H.DodgeWant) < 1.e5f;
			if (bDodge) { Line = H.DodgeWant; }
			Line = FMath::Clamp(Line, -(Half - 250.f), Half - 250.f);
			const FVector RoadRight = Track.GetTransformAtDistance(D).GetRotation().GetRightVector().GetSafeNormal2D();
			const float Across = (float)FVector::DotProduct(Car.GetVelocity(), RoadRight);
			const FApexTrackRoad& Road = Track.GetRoad(0);
			const float Bend = Road.Samples[FMath::FloorToInt(Lead / Road.Spacing) % Road.Samples.Num()].Curvature;
			const float Quick = bDodge ? 2.1f : 1.5f;      // 1/s, how fast it goes for the line
			const float Rate = V * Bend + ((Line - Lat) * Quick * Quick - Across * 1.9f * Quick) / V;
			float Want = FMath::Clamp(Rate / FMath::Max(Car.GetMaxYawRateRad(), 0.05f) * (1.f + 0.2f * Noise(0.9f, 4.f) * Miss), -1.f, 1.f);

			// The speed that still makes the corners ahead, as judged by eye.
			float Plan = 1.e6f;
			for (float S = 0.f; S < 20000.f; S += 1500.f)
			{
				const float C = Track.GetRecommendedSpeedKmh(Wrap(D + S)) * ApexConst::KmhToCms * (0.93f + 0.09f * H.Skill + 0.05f * Noise(0.23f, 2.f));
				Plan = FMath::Min(Plan, FMath::Sqrt(C * C + 2.f * 1050.f * S));
			}

			// Took the fork, on purpose or not: stay on that road.
			if (const USplineComponent* Fork = FMath::Abs(Lat) > Track.GetWidthAtDistance(D) * 0.5f + 150.f ? Track.GetShortcutSpline(0) : nullptr)
			{
				const float Key = Fork->FindInputKeyClosestToWorldLocation(X.GetLocation());
				const float Along = Fork->GetDistanceAlongSplineAtSplineInputKey(Key);
				if (Along > 100.f && Along < Fork->GetSplineLength() - 300.f && FVector::Dist2D(Fork->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), X.GetLocation()) < 1500.f)
				{
					const float Ahead = FMath::Clamp(900.f + V * 0.5f, 1100.f, 5200.f);
					const FVector L = X.InverseTransformPositionNoScale(Fork->GetLocationAtDistanceAlongSpline(Along + Ahead, ESplineCoordinateSpace::World));
					Want = FMath::Clamp(V * 2.f * FMath::Sin(FMath::Atan2((float)L.Y, (float)L.X)) / FMath::Max((float)L.Size2D(), 400.f) / FMath::Max(Car.GetMaxYawRateRad(), 0.05f), -1.f, 1.f);
				}
			}
			if (Car.IsAirborne() && H.Skill > 0.45f) { Want = 0.f; }     // (a beginner keeps steering in the air)
			H.Head = (H.Head + 1) % 64;
			H.Delay[H.Head] = Want;
			H.PlanDelay[H.Head] = Plan;
			const int32 Late = FMath::Clamp(FMath::RoundToInt((0.14f + 0.14f * Miss) / FMath::Max(Dt, 0.004f)), 1, 60);
			Want = H.Delay[(H.Head - Late + 64) % 64];
			Plan = H.PlanDelay[(H.Head - Late + 64) % 64];

			// Fingers: a key is down or up, and never for less than 60 ms. Holding for a bend, tapping for a drift of the line.
			H.KeyAge += Dt;
			H.Acc = FMath::Clamp(H.Acc + (Want - (float)H.Key) * Dt, -0.12f, 0.12f);
			if (H.KeyAge > 0.06f)
			{
				const int32 Now = FMath::Abs(Want) > 0.72f ? FMath::RoundToInt(FMath::Sign(Want)) : (H.Acc > 0.035f ? 1 : (H.Acc < -0.035f ? -1 : 0));
				if (Now != H.Key) { H.Key = Now; H.KeyAge = 0.f; }
			}
			H.bBrake = V > Plan + (H.bBrake ? -60.f : 420.f);
			H.DriftRest -= Dt;
			H.HandTimer -= Dt;
			if (H.DriftRest <= 0.f && !Car.IsDrifting() && FMath::Abs(Want) > 0.65f && Want * Bend > 0.f && FMath::Abs(Bend) * V > 0.45f * Car.GetMaxYawRateRad() && V > 3200.f && V > Plan * 0.93f)
			{
				H.DriftRest = 3.f;
				if (H.Rand.FRand() < 0.6f) { H.HandTimer = 0.28f; }
			}
			H.NitroOff -= Dt;
			const bool bStraight = Plan > V + 900.f && FMath::Abs(Want) < 0.45f && Car.GetNumWheelsOnGround() > 2;
			if (H.bBoost)
			{
				H.bBoost = Plan > V - 200.f && Car.GetNitroAmount() > 0.02f;
				if (!H.bBoost) { H.NitroOff = 0.5f; }
				else if (Car.GetNitroTier() == EApexNitroTier::Normal && H.Rand.FRand() < Dt * 0.35f * H.Skill) { H.bBoost = false; H.NitroOff = 0.5f + 0.18f * H.Rand.FRand(); }
			}
			else { H.bBoost = H.NitroOff <= 0.f && bStraight && Car.GetNitroAmount() > 0.25f; }

			Car.SetThrottle(H.bBrake ? 0.f : 1.f);
			Car.SetBrake(H.bBrake ? 1.f : 0.f);
			Car.SetSteering((float)H.Key);
			Car.SetHandbrake(H.HandTimer > 0.f);
			Car.SetNitroHeld(H.bBoost);
			Steer = (float)H.Key;
			H.Slow += V < 60.f * ApexConst::KmhToCms ? Dt : 0.f;
			H.Air += Car.IsAirborne() ? Dt : 0.f;
			H.Metres += V * Dt * 0.01f;
			H.WorstLat = FMath::Max(H.WorstLat, FMath::Abs(Lat));
		}

		void LogHuman(const AApexVehicle& Car, const TCHAR* What)
		{
			const FApexDriveStats& S = Car.Stats;
			const FHuman& H = Human;
			UE_LOG(LogApex, Display, TEXT("ApexHuman: %s skill %.2f: %.1f s, %.0f m, mean %.0f km/h | wrecks %d resets %d flips %d | wall hits %d (hard %d), below 60 km/h %.1f s, off road %.1f s | drifts %d for %.1f s, near misses %d, takedowns %d, smashes %d, bumps %d, tow %.1f s, air %.1f s, walls cost %.0f km/h, steps round %d | nitro burnt %.1f s, bar gained %.2f"),
				What, H.Skill, H.T, H.Metres, H.Metres / FMath::Max(H.T, 0.1f) * 3.6f, S.Wrecks, S.Resets, S.Rightings, S.WallHits, S.HardWallHits, H.Slow, S.OffTime,
				S.Drifts, S.DriftTime, S.NearMisses, S.Takedowns, S.Smashes, S.Bumps, S.DraftTime, H.Air, S.WallSpeedLost * ApexConst::CmsToKmh, S.Snags, S.NitroTime, S.NitroGained);
		}

		// ------------------------------------------------------------------------------------------- torture
		enum class EState : uint8 { RoofFast, RoofSlow, Side, Tumble, DropOnRoof, OverWallFast, InCity, BelowRoad, NoseInWall, NoseStand, FlungOut, BehindWall, SpinFlat, JumpGap, Count };
		const TCHAR* StateName(EState S)
		{
			static const TCHAR* Names[] = { TEXT("roof 290 km/h"), TEXT("roof 60 km/h"), TEXT("on its side 160 km/h"), TEXT("tumbling 3 m up"), TEXT("dropped on its roof from 8 m"), TEXT("over the wall 240 km/h"),
				TEXT("60 m out in the scenery"), TEXT("30 m under the road"), TEXT("nose in the wall"), TEXT("standing on its nose"), TEXT("flung out at 300 km/h, 25 m up"), TEXT("behind the wall, parked"), TEXT("flat spin 200 km/h"), TEXT("in a jump gap") };
			return Names[(int32)S];
		}
		struct FCase { TWeakObjectPtr<AApexVehicle> Car; EState State = EState::RoofFast; float At = 0.f, T = 0.f, GoodFor = 0.f, Lost = -1.f; };
		struct FTorture
		{
			bool bOn = false;
			int32 Next = 0, Total = 0, Fails = 0;
			float Wave = 0.f;
			TArray<FCase> Cases;
			TMap<EState, TArray<float>> Lost;
			float Worst = 0.f;
		} Torture;
		constexpr int32 PlacesPerState = 6;
		constexpr float GiveUp = 9.f;

		void Throw(AApexVehicle& Car, const AApexTrack& Track, EState State, float D)
		{
			for (const FApexTrackFeature& F : Track.GetFeatures())
			{
				if (State == EState::JumpGap && F.Road == 0 && F.Type == EApexTrackFeatureType::BigJump) { D = F.Distance + F.Gap * 0.5f; break; }
			}
			const float Half = Track.GetWidthAtDistance(D) * 0.5f;
			const float Side = FMath::RandBool() ? 1.f : -1.f;
			float Lane = FMath::FRandRange(-0.4f, 0.4f) * Half, Up = 0.f, Kmh = 0.f, OutKmh = 0.f;
			FRotator Pose = FRotator::ZeroRotator;
			FVector Spin = FVector::ZeroVector;
			switch (State)
			{
			case EState::RoofFast: Pose.Roll = 178.f; Up = 20.f; Kmh = 290.f; break;
			case EState::RoofSlow: Pose.Roll = 180.f; Up = 20.f; Kmh = 60.f; break;
			case EState::Side: Pose.Roll = 90.f * Side; Up = 70.f; Kmh = 160.f; break;
			case EState::Tumble: Pose = FRotator(20.f, 30.f, 60.f); Up = 300.f; Kmh = 200.f; Spin = FVector(420.f, 160.f, 200.f); break;
			case EState::DropOnRoof: Pose.Roll = 175.f; Up = 800.f; Kmh = 180.f; break;
			case EState::OverWallFast: Lane = Side * (Half + 900.f); Up = 80.f; Kmh = 240.f; OutKmh = 30.f; break;
			case EState::InCity: Lane = Side * (Half + 6000.f); Up = 150.f; Kmh = 90.f; break;
			case EState::BelowRoad: Up = -3000.f; Kmh = 120.f; break;
			case EState::NoseInWall: Lane = Side * (Half - 260.f); Pose.Yaw = 88.f * Side; break;
			case EState::NoseStand: Pose.Pitch = -84.f; Up = 180.f; break;
			case EState::FlungOut: Lane = Side * (Half + 100.f); Up = 2500.f; Kmh = 200.f; OutKmh = 220.f; Spin = FVector(90.f, 0.f, 60.f); break;
			case EState::BehindWall: Lane = Side * (Half + 190.f); Up = 40.f; break;
			case EState::SpinFlat: Kmh = 200.f; Spin = FVector(0.f, 0.f, 540.f); break;
			case EState::JumpGap: Up = -350.f; Kmh = 110.f; break;
			default: break;
			}
			FTransform T = Track.GetTransformAtDistance(D, FMath::Clamp(Lane, -Half - 6500.f, Half + 6500.f));
			const FQuat Road = T.GetRotation();
			T.SetLocation(T.GetLocation() + FVector(0.f, 0.f, Up + 5.f - Car.GetGroundLocalZ()));
			T.SetRotation(Road * Pose.Quaternion());
			Car.TeleportTo(T);
			Car.SetGhosted(false);
			Car.GetBody()->SetPhysicsLinearVelocity((Road.GetForwardVector() * Kmh + Road.GetRightVector() * (Side * OutKmh)) * ApexConst::KmhToCms);
			Car.GetBody()->SetPhysicsAngularVelocityInDegrees(Road.RotateVector(Spin));
		}

		void TickTorture(AApexVehicle& Player, const AApexTrack& Track, float Dt)
		{
			FTorture& Q = Torture;
			const float Lap = Track.GetLapLength();
			bool bBusy = false;
			for (FCase& C : Q.Cases)
			{
				AApexVehicle* Car = C.Car.Get();
				if (!Car || C.Lost >= 0.f) { continue; }
				C.T += Dt;
				const FTransform X = Car->GetActorTransform();
				const FVector Along = Track.GetTransformAtDistance(Track.GetDistanceAlongTrack(X.GetLocation())).GetRotation().GetForwardVector();
				const bool bGood = C.T > 0.35f && !Car->IsWrecked() && Car->GetNumWheelsOnGround() >= 3 && X.GetUnitAxis(EAxis::Z).Z > 0.7 && !Track.IsOffTrack(X.GetLocation())
					&& FVector::DotProduct(X.GetUnitAxis(EAxis::X), Along) > 0.5 && Car->GetForwardSpeedKmh() > 50.f;
				C.GoodFor = bGood ? C.GoodFor + Dt : 0.f;
				if (C.GoodFor > 0.25f || C.T > GiveUp)
				{
					const bool bFail = C.GoodFor <= 0.25f;
					C.Lost = bFail ? GiveUp : C.T - C.GoodFor;
					Q.Fails += bFail ? 1 : 0;
					Q.Lost.FindOrAdd(C.State).Add(C.Lost);
					Q.Worst = FMath::Max(Q.Worst, C.Lost);
					if (bFail || C.Lost > 3.f)
					{
						UE_LOG(LogApex, Warning, TEXT("ApexTorture: %s '%s'%s %s at %.0f m: %.2f s (now at %.0f m lat %.1f, %.0f km/h, up.z %.2f, wheels %d)"), bFail ? TEXT("FAIL") : TEXT("SLOW"), *Car->RacerName.ToString(),
							Car->IsPlayerCar() ? TEXT(" (player)") : TEXT(""), StateName(C.State), C.At / 100.f, C.Lost, Track.GetDistanceAlongTrack(X.GetLocation()) / 100.f, Track.GetLateralOffset(X.GetLocation()) / 100.f,
							Car->GetForwardSpeedKmh(), X.GetUnitAxis(EAxis::Z).Z, Car->GetNumWheelsOnGround());
					}
				}
				bBusy |= C.Lost < 0.f;
			}
			if (bBusy) { return; }
			const int32 NumStates = (int32)EState::Count;
			if (Q.Next >= NumStates * PlacesPerState)
			{
				float Sum = 0.f;
				int32 N = 0;
				for (int32 s = 0; s < NumStates; ++s)
				{
					float A = 0.f, W = 0.f;
					const TArray<float>& L = Q.Lost.FindOrAdd((EState)s);
					for (const float F : L) { A += F; W = FMath::Max(W, F); }
					Sum += A;
					N += L.Num();
					UE_LOG(LogApex, Display, TEXT("ApexTorture: %-32s %d cars, mean %.2f s, worst %.2f s"), StateName((EState)s), L.Num(), A / FMath::Max(L.Num(), 1), W);
				}
				UE_LOG(LogApex, Display, TEXT("ApexTorture: DONE on %s: %d cases, mean %.2f s, worst %.2f s, never recovered %d"), *Track.GetTrackId().ToString(), N, Sum / FMath::Max(N, 1), Q.Worst, Q.Fails);
				Q.bOn = false;
				return;
			}
			// A wave: every car gets the next state at the next place, spread round the lap (tunnel, bridge, city, cliffs).
			Q.Cases.Reset();
			TArray<AApexVehicle*> Cars;
			if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(&Player))
			{
				for (AApexVehicle* V : GM->GetVehicles()) { if (V) { Cars.Add(V); } }
			}
			for (AApexVehicle* V : Cars)
			{
				if (Q.Next >= NumStates * PlacesPerState) { break; }
				FCase C;
				C.Car = V;
				C.State = (EState)(Q.Next % NumStates);
				C.At = Lap * FMath::Frac((float)Q.Next * 0.6180339f + 0.03f);
				Throw(*V, Track, C.State, C.At);
				Q.Cases.Add(C);
				++Q.Next;
			}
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
				Place(Car, *Track, D, Num(3, 0.f), Num(2, 0.f), Num(4, 0.f), Num(5, 0.f));
			}
			else if (Cmd == TEXT("traffic") && Track)
			{
				const float D = Track->GetDistanceAlongTrack(Car.GetActorLocation()) + Num(1, 20.f) * 100.f;
				AApexTrafficCar* T = World->SpawnActor<AApexTrafficCar>(AApexTrafficCar::StaticClass(), FTransform(Track->GetTransformAtDistance(D).GetLocation() + FVector(0.f, 0.f, 5000.f)));
				if (T)
				{
					T->InitTraffic(nullptr, Track);
					T->Configure((EApexTrafficVariant)FMath::Clamp((int32)Num(4, 0.f), 0, 2), FLinearColor(0.5f, 0.5f, 0.52f));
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
			else if (Cmd == TEXT("key") && W.Num() == 3 && (W[2] == TEXT("down") || W[2] == TEXT("up")))
			{
				if (APlayerController* PC = World->GetFirstPlayerController())
				{
					const bool bDown = W[2] == TEXT("down");
					PC->InputKey(FInputKeyEventArgs::CreateSimulated(FKey(*W[1]),
						bDown ? IE_Pressed : IE_Released, bDown ? 1.f : 0.f));
				}
			}
			else if (Cmd == TEXT("camera")) { Car.CycleCamera(); }
			else if (Cmd == TEXT("cmd")) { if (GEngine) { GEngine->Exec(World, *Line.RightChop(4)); } }
			else if (Cmd == TEXT("warm")) { if (UApexVehicleFXComponent* FX = Car.GetFX()) { FX->WarmUpEffects(Num(1, 1.f) > 0.f); } }
			else if (Cmd == TEXT("feel"))
			{
				const FString Which = W.IsValidIndex(1) ? W[1] : TEXT("keys");
				Car.ForceSteerFeel(Which == TEXT("ai") ? EApexSteerFeel::Ai : (Which == TEXT("stick") ? EApexSteerFeel::Stick : EApexSteerFeel::Keys));
			}
			else if (Cmd == TEXT("shot"))
			{
				ShotFrame = GFrameCounter;
				FScreenshotRequest::RequestScreenshot(Prefix + TEXT("_") + (W.IsValidIndex(1) ? W[1] : TEXT("shot")), true, false);
			}
			else if (Cmd == TEXT("seq"))
			{
				SeqName = W.IsValidIndex(1) ? W[1] : TEXT("seq");
				SeqLeft = (int32)Num(2, 6.f);
				SeqIndex = 0;
			}
			else if (Cmd == TEXT("human"))
			{
				Human = FHuman();
				Human.bOn = true;
				Human.bRace = W.IsValidIndex(1) && W[1] == TEXT("race");
				Human.Left = Human.bRace ? 1.e6f : Num(1, 60.f);
				Human.Skill = FMath::Clamp(Num(2, 0.5f), 0.f, 1.f);
				Human.Rand.Initialize(FMath::Rand());
				Car.Stats = FApexDriveStats();
				Label = TEXT("human");
				return false;
			}
			else if (Cmd == TEXT("throw") && Track)
			{
				Throw(Car, *Track, (EState)FMath::Clamp((int32)Num(1, 0.f), 0, (int32)EState::Count - 1), Track->GetDistanceAlongTrack(Car.GetActorLocation()));
			}
			else if (Cmd == TEXT("torture"))
			{
				Torture = FTorture();
				Torture.bOn = true;
				if (AApexTrafficManager* TM = AApexTrafficManager::Get(&Car)) { TM->SetTrafficActive(false); }
				Label = TEXT("torture");
				return false;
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
				Thr = Steer = Brk = AirRoll = 0.f;
				Hold = -1.f;
				bPlayerInput = bHand = bNitro = false;
				for (int32 i = 1; i < W.Num(); ++i)
				{
					FString Key, Text;
					if (!W[i].Split(TEXT("="), &Key, &Text)) { continue; }
					const float V = FCString::Atof(*Text);
					if (Key == TEXT("player")) { bPlayerInput = V > 0.f; }
					else if (Key == TEXT("thr")) { Thr = V; }
					else if (Key == TEXT("steer")) { Steer = V; }
					else if (Key == TEXT("brk")) { Brk = V; }
					else if (Key == TEXT("roll")) { AirRoll = V; }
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
			const FVector W = Car.GetBody()->GetPhysicsAngularVelocityInDegrees();
			const float Yaw = (float)FVector::DotProduct(W, X.GetUnitAxis(EAxis::Z));
			const float RollRate = -(float)FVector::DotProduct(W, X.GetUnitAxis(EAxis::X));
			const float PitchRate = -(float)FVector::DotProduct(W, X.GetUnitAxis(EAxis::Y));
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
			Rows.Add(FString::Printf(TEXT("%.4f,%.5f,%s,%.2f,%.3f,%.4f,%.3f,%.3f,%.1f,%.1f,%.2f,%.2f,%d,%d,%d,%.1f,%.1f,%.1f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f,%.3f,%.2f,%.3f,%.2f,%.2f,%.2f"),
				Clock, Dt, *Label, Car.GetSpeedKmh(), Steer, Car.GetSteering(), Yaw, Slip, VL.Y, V.Z, R.Roll, R.Pitch, Car.GetNumWheelsOnGround(),
				Car.IsAirborne() ? 1 : 0, Car.IsWrecked() ? 1 : 0, L.X, L.Y, L.Z, C.X, C.Y, C.Z, CR.Yaw, CR.Pitch, CR.Roll, Fov, Sx, Sy,
				Car.GetWheelMotion() ? Car.GetWheelMotion()->GetSlipRatio(2) : 0.f, FMath::RadiansToDegrees(Car.GetMaxYawRateRad()), AirRoll, RollRate, PitchRate, R.Yaw));
		}
	}

	bool IsOn()
	{
		static const bool b = FParse::Value(FCommandLine::Get(), TEXT("ApexDrive="), ScriptFile);
		return b;
	}

	void Tick(AApexVehicle& Car, float Dt, float PlayerSteer, float PlayerRoll)
	{
		if (!bLoaded)
		{
			Load();
			Car.ForceSteerFeel(EApexSteerFeel::Keys);
		}
		if (!Car.IsInputEnabled() && Clock <= 0.f)
		{
			return;
		}
		if (bDone)
		{
			return;
		}
		if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(&Car); GM && GM->GetPhase() == EApexRacePhase::Finished && !Human.bOn)
		{
			return;   // the victory lap's autopilot has the wheel
		}
		Clock += Dt;
		if (Human.bOn || Torture.bOn)
		{
			AirRoll = 0.f;
			Car.SetAirRoll(0.f);
			const AApexTrack* Track = AApexTrack::Get(&Car);
			if (Track)
			{
				Human.Skill = Torture.bOn ? 0.7f : Human.Skill;
				DriveHuman(Car, *Track, Dt);
				if (Torture.bOn) { TickTorture(Car, *Track, Dt); }
			}
			if (Human.bOn)
			{
				Human.Left -= Dt;
				const AApexRaceGameMode* GM = AApexRaceGameMode::Get(&Car);
				const bool bFinished = GM && GM->GetPhase() == EApexRacePhase::Finished;
				if (Human.Left <= 0.f || bFinished)
				{
					LogHuman(Car, Human.bRace ? TEXT("RACE") : TEXT("DRIVE"));
					Human.bOn = false;
					FFileHelper::SaveStringArrayToFile(Rows, *CsvFile);
				}
			}
			if ((++Frame % 6) == 0) { Record(Car, Dt); }
			return;
		}
		Left -= Dt;
		while (Left <= 0.f && Next < Lines.Num() && Command(Car, Lines[Next++])) {}
		if (bPlayerInput)
		{
			Steer = PlayerSteer;
			AirRoll = PlayerRoll;
		}
		else
		{
			Car.SetThrottle(Thr);
			Car.SetSteering(Steer);
			Car.SetBrake(Brk);
			Car.SetAirRoll(AirRoll);
			Car.SetHandbrake(bHand);
			Car.SetNitroHeld(bNitro);
		}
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
		if (SeqLeft > 0 && ShotFrame != GFrameCounter)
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
