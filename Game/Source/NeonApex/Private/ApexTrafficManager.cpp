#include "ApexTrafficManager.h"
#include "ApexTrafficCar.h"
#include "ApexTrack.h"
#include "ApexRaceGameMode.h"
#include "ApexVehicle.h"
#include "ApexTypes.h"

#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"

namespace
{
	// Civilian paint: muted, believable, so the neon racers pop against them.
	const FLinearColor CivilianPaints[] = {
		FLinearColor(0.55f, 0.56f, 0.58f), // silver
		FLinearColor(0.85f, 0.85f, 0.82f), // white
		FLinearColor(0.02f, 0.02f, 0.025f),// black
		FLinearColor(0.03f, 0.06f, 0.18f), // navy
		FLinearColor(0.25f, 0.02f, 0.03f), // maroon
		FLinearColor(0.04f, 0.15f, 0.07f), // forest
		FLinearColor(0.6f, 0.52f, 0.38f),  // beige
		FLinearColor(0.9f, 0.62f, 0.04f),  // cab yellow
		FLinearColor(0.25f, 0.45f, 0.7f),  // sky blue
		FLinearColor(0.15f, 0.15f, 0.17f), // graphite
	};
	constexpr int32 NumCivilianPaints = UE_ARRAY_COUNT(CivilianPaints);
	constexpr float RecycleMinAhead = 45000.f; // recycled cars reappear out of sight (450 m+)
}

AApexTrafficManager::AApexTrafficManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

AApexTrafficManager* AApexTrafficManager::Get(const UObject* WorldContext)
{
	UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	if (!World)
	{
		return nullptr;
	}
	if (TActorIterator<AApexTrafficManager> It(World); It)
	{
		return *It;
	}
	return nullptr;
}

void AApexTrafficManager::BeginPlay()
{
	Super::BeginPlay();
	Track = AApexTrack::Get(this);
	Cars.Reserve(DesiredCount);
}

float AApexTrafficManager::Wrap(float D) const
{
	if (LapLength <= 0.f)
	{
		return D;
	}
	float R = FMath::Fmod(D, LapLength);
	if (R < 0.f)
	{
		R += LapLength;
	}
	return R >= LapLength ? 0.f : R;
}

float AApexTrafficManager::SignedWrap(float D) const
{
	const float R = Wrap(D);
	return R > LapLength * 0.5f ? R - LapLength : R;
}

int32 AApexTrafficManager::NearestLaneIndex(float Lateral) const
{
	int32 Best = 0;
	float BestDist = TNumericLimits<float>::Max();
	for (int32 i = 0; i < Lanes.Num(); ++i)
	{
		const float D = FMath::Abs(Lanes[i] - Lateral);
		if (D < BestDist)
		{
			BestDist = D;
			Best = i;
		}
	}
	return Best;
}

bool AApexTrafficManager::IsLaneClear(float Distance, float Lane, float GapAhead, float GapBehind, const AApexTrafficCar* Ignore) const
{
	for (const AApexTrafficCar* Car : Cars)
	{
		if (!Car || Car == Ignore || !Car->IsActiveTraffic() || Car->IsSmashed())
		{
			continue;
		}
		const bool bSameLane = FMath::Abs(Car->GetTargetLane() - Lane) < 200.f || FMath::Abs(Car->GetLateralOffset() - Lane) < 200.f;
		if (!bSameLane)
		{
			continue;
		}
		const float Rel = SignedWrap(Car->GetTrackDistance() - Distance);
		if (Rel < GapAhead && Rel > -GapBehind)
		{
			return false;
		}
	}
	return true;
}

namespace
{
	constexpr float LineWindow = 3000.f;     // cm ahead and behind: cars this close together make one obstacle
}

bool AApexTrafficManager::LeavesLine(float Distance, float Lane, const AApexTrafficCar* Ignore) const
{
	const int32 N = Lanes.Num();
	if (N < 3)
	{
		return true;
	}
	uint32 Taken = 1u << NearestLaneIndex(Lane);
	for (const AApexTrafficCar* Car : Cars)
	{
		if (!Car || Car == Ignore || !Car->IsActiveTraffic() || Car->IsSmashed() || FMath::Abs(SignedWrap(Car->GetTrackDistance() - Distance)) > LineWindow)
		{
			continue;
		}
		Taken |= 1u << NearestLaneIndex(Car->GetLateralOffset());
		Taken |= 1u << NearestLaneIndex(Car->GetTargetLane());
	}
	for (int32 i = 0; i + 1 < N; ++i)
	{
		if (!(Taken & (3u << i)))
		{
			return true;
		}
	}
	return false;
}

void AApexTrafficManager::OpenBlocks()
{
	Yielding.Reset();
	// Front to back along the road: whoever closes the last line behind the cars in front falls back until it is gone.
	TArray<AApexTrafficCar*, TInlineAllocator<24>> Order;
	for (AApexTrafficCar* Car : Cars)
	{
		if (Car && Car->IsActiveTraffic() && !Car->IsSmashed())
		{
			Order.Add(Car);
		}
	}
	Order.Sort([this](const AApexTrafficCar& A, const AApexTrafficCar& B) { return SignedWrap(A.GetTrackDistance() - LastPlayerDist) > SignedWrap(B.GetTrackDistance() - LastPlayerDist); });
	const int32 N = Lanes.Num();
	for (int32 i = 0; i < Order.Num() && N >= 3; ++i)
	{
		const float D = Order[i]->GetTrackDistance();
		uint32 Taken = 0;
		for (int32 j = 0; j <= i; ++j)
		{
			if (!Yielding.Contains(Order[j]) && SignedWrap(Order[j]->GetTrackDistance() - D) < LineWindow * 1.3f)
			{
				Taken |= 1u << NearestLaneIndex(Order[j]->GetTargetLane());
				Taken |= 1u << NearestLaneIndex(Order[j]->GetLateralOffset());
			}
		}
		bool bOpen = false;
		for (int32 k = 0; k + 1 < N; ++k)
		{
			bOpen |= !(Taken & (3u << k));
		}
		if (!bOpen)
		{
			Yielding.Add(Order[i]);
		}
	}
	++NumLooks;
	NumBlocks += Yielding.Num() > 0 ? 1 : 0;
}

float AApexTrafficManager::DistanceToRampZone(const AApexTrack& InTrack, float Distance)
{
	const float Lap = InTrack.GetLapLength();
	if (Lap <= 1000.f)
	{
		return 1.e6f;
	}
	float Best = 1.e6f;
	auto Zone = [&](float From, float To)
	{
		auto Ahead = [Lap](float D) { const float R = FMath::Fmod(D, Lap); return R < 0.f ? R + Lap : R; };
		Best = Ahead(Distance - From) < To - From ? 0.f : FMath::Min(Best, Ahead(From - Distance));
	};
	constexpr float RunUp = 14000.f;
	for (const FApexTrackFeature& F : InTrack.GetFeatures())
	{
		if (F.Road != 0)
		{
			continue;
		}
		switch (F.Type)
		{
		case EApexTrackFeatureType::BigJump:    Zone(F.Distance - F.Length - RunUp, F.Distance + F.Gap + 33000.f); break;   // flights reach 300 m
		case EApexTrackFeatureType::BarrelRoll: Zone(F.Distance - F.Length - RunUp, F.Distance + 14000.f); break;
		case EApexTrackFeatureType::Kicker:     Zone(F.Distance - F.Length - 10000.f, F.Distance + 11000.f); break;
		default: break;
		}
		if (Best <= 0.f) { return 0.f; }
	}
	for (const FVector& L : InTrack.GetRampLines())
	{
		Zone((float)L.X - RunUp, (float)L.Y + 33000.f);
		if (Best <= 0.f) { return 0.f; }
	}
	return Best;
}

void AApexTrafficManager::ReleaseCar(AApexTrafficCar* Car)
{
	if (Car)
	{
		Car->Deactivate(); // picked up and re-placed by the next Tick
	}
}

void AApexTrafficManager::SetTrafficActive(bool bInActive)
{
	bTrafficActive = bInActive;
	if (!bTrafficActive)
	{
		for (AApexTrafficCar* Car : Cars)
		{
			if (Car && Car->IsActiveTraffic())
			{
				Car->Deactivate();
			}
		}
	}
}

bool AApexTrafficManager::PlaceCar(AApexTrafficCar* Car, float PlayerDist, bool bPreRace, int32 NumBehind)
{
	if (!Car || Lanes.Num() == 0)
	{
		return false;
	}
	// First fill (and pre-race) uses the whole band; recycled cars come back out of sight.
	const bool bInitialFill = bPreRace || !Car->HasEverBeenPlaced();
	for (int32 Attempt = 0; Attempt < 12; ++Attempt)
	{
		const bool bBehind = !bPreRace && NumBehind < DesiredBehind && FMath::FRand() < 0.5f;
		float Rel;
		if (bBehind)
		{
			Rel = -FMath::FRandRange(SpawnBehindMin, SpawnBehindMax);
		}
		else
		{
			float MinAhead = bInitialFill ? SpawnAheadMin : FMath::Max(SpawnAheadMin, RecycleMinAhead);
			if (bPreRace)
			{
				MinAhead = FMath::Max(MinAhead, PreRaceClearDistance); // keep the grid and the launch clear
			}
			Rel = FMath::FRandRange(MinAhead, FMath::Max(MinAhead + 1000.f, SpawnAheadMax));
		}
		const float D = Wrap(PlayerDist + Rel);

		// Never start on or near a ramp's stretch of road: 400 m to go, so the player catches it before it has to pull over.
		if (DistanceToRampZone(*Track, D) < 40000.f)
		{
			continue;
		}
		const float Lane = Lanes[FMath::RandRange(0, Lanes.Num() - 1)];
		if (!IsLaneClear(D, Lane, 4000.f, 4000.f, Car) || !LeavesLine(D, Lane, Car))
		{
			continue;
		}
		// Never teleport a solid kinematic car into (or right next to) a racer.
		{
			const FVector SpawnLoc = Track->GetTransformAtDistance(D, Lane).GetLocation();
			bool bRacerNear = false;
			if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this))
			{
				for (const AApexVehicle* V : GM->GetVehicles())
				{
					if (V && FVector::DistSquared(V->GetActorLocation(), SpawnLoc) < FMath::Square(7000.f))
					{
						bRacerNear = true;
						break;
					}
				}
			}
			if (bRacerNear)
			{
				continue;
			}
		}

		EApexTrafficVariant Variant = EApexTrafficVariant::Sedan;
		float Kmh = FMath::FRandRange(100.f, 140.f);
		const float Roll = FMath::FRand();
		if (Roll > 0.85f)
		{
			Variant = EApexTrafficVariant::Truck;
			Kmh = FMath::FRandRange(80.f, 100.f);
		}
		else if (Roll > 0.6f)
		{
			Variant = EApexTrafficVariant::Van;
			Kmh = FMath::FRandRange(90.f, 120.f);
		}
		Car->Configure(Variant, CivilianPaints[FMath::RandRange(0, NumCivilianPaints - 1)]);
		Car->PlaceOnTrack(D, Lane, Kmh);
		return true;
	}
	return false;
}

void AApexTrafficManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!Track)
	{
		Track = AApexTrack::Get(this);
		if (!Track)
		{
			return;
		}
	}
	LapLength = Track->GetLapLength();
	if (LapLength <= 1000.f)
	{
		return;
	}
	if (Lanes.Num() == 0)
	{
		Lanes = Track->GetTrafficLaneOffsets(); // once: returns by value
		if (Lanes.Num() == 0)
		{
			Lanes = { -450.f, -150.f, 150.f, 450.f };
		}
		Lanes.Sort();
	}

	UWorld* World = GetWorld();
	// Grow the pool a couple of cars per frame (spawning is the only allocation, and only at start).
	for (int32 n = 0; n < 2 && Cars.Num() < DesiredCount; ++n)
	{
		const FTransform SpawnT(FVector(0.f, 0.f, -60000.f));
		AApexTrafficCar* Car = World->SpawnActorDeferred<AApexTrafficCar>(AApexTrafficCar::StaticClass(), SpawnT, this, nullptr,
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Car)
		{
			break;
		}
		Car->InitTraffic(this, Track);
		Car->FinishSpawning(SpawnT);
		Car->Deactivate();
		Cars.Add(Car);
	}

	if (!bTrafficActive)
	{
		return;
	}

	const APawn* PlayerPawn = UGameplayStatics::GetPlayerPawn(this, 0);
	if (!PlayerPawn)
	{
		return;
	}
	const float PlayerDist = Track->GetDistanceAlongTrack(PlayerPawn->GetActorLocation());
	LastPlayerDist = PlayerDist;

	const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this);
	const EApexRacePhase Phase = GM ? GM->GetPhase() : EApexRacePhase::Racing;
	const bool bPreRace = (Phase == EApexRacePhase::PreRace || Phase == EApexRacePhase::Countdown);

	int32 NumBehind = 0;
	for (const AApexTrafficCar* Car : Cars)
	{
		if (Car && Car->IsActiveTraffic() && !Car->IsSmashed() && SignedWrap(Car->GetTrackDistance() - PlayerDist) < 0.f)
		{
			++NumBehind;
		}
	}

	int32 Placements = 0; // spread the work: at most 2 placements per frame
	for (AApexTrafficCar* Car : Cars)
	{
		if (!Car)
		{
			continue;
		}
		if (Car->IsActiveTraffic())
		{
			if (Car->IsSmashed())
			{
				continue; // tumbling; it releases itself after its despawn delay
			}
			const float Rel = SignedWrap(Car->GetTrackDistance() - PlayerDist);
			// A car nearing a jump is recycled only where the player cannot see it pop; close by, it pulls over and stops.
			const bool bJumpRecycle = Car->WantsRecycle() && (Rel < -3000.f || Rel > 25000.f);
			const bool bTooFar = Rel < -RecycleBehind || Rel > RecycleAhead;
			const bool bOnGrid = bPreRace && Rel > -6000.f && Rel < PreRaceClearDistance * 0.5f;
			if ((bTooFar || bJumpRecycle || bOnGrid) && Placements < 2)
			{
				if (Rel < 0.f)
				{
					--NumBehind;
				}
				if (PlaceCar(Car, PlayerDist, bPreRace, NumBehind))
				{
					++Placements;
					if (SignedWrap(Car->GetTrackDistance() - PlayerDist) < 0.f)
					{
						++NumBehind;
					}
				}
				else
				{
					Car->Deactivate();
				}
			}
		}
		else if (Placements < 2)
		{
			if (PlaceCar(Car, PlayerDist, bPreRace, NumBehind))
			{
				++Placements;
				if (SignedWrap(Car->GetTrackDistance() - PlayerDist) < 0.f)
				{
					++NumBehind;
				}
			}
		}
	}

	UpdateFollowing(DeltaSeconds);
}

void AApexTrafficManager::UpdateFollowing(float DeltaSeconds)
{
	BlockTimer -= DeltaSeconds;
	if (BlockTimer <= 0.f)
	{
		BlockTimer = 0.2f;
		OpenBlocks();
	}
	// Racers on the road, for the civilians to see: nobody drives into the back of a car that stands on the grid.
	struct FRacer { float Dist, Lateral, Speed; };
	TArray<FRacer, TInlineAllocator<8>> Racers, Tails;
	if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this))
	{
		for (const AApexVehicle* V : GM->GetVehicles())
		{
			if (V && !V->IsWrecked() && V->GetSpeedKmh() > 40.f && V->GetSpeedKmh() < 190.f)
			{
				Tails.Add({ Track->GetDistanceAlongTrack(V->GetActorLocation()), Track->GetLateralOffset(V->GetActorLocation()), FMath::Max(V->GetForwardSpeedKmh(), 0.f) * ApexConst::KmhToCms });
			}
			if (V && !V->IsWrecked() && V->GetSpeedKmh() < 110.f)
			{
				Racers.Add({ Track->GetDistanceAlongTrack(V->GetActorLocation()), Track->GetLateralOffset(V->GetActorLocation()), FMath::Max(V->GetForwardSpeedKmh(), 0.f) * ApexConst::KmhToCms });
			}
		}
	}
	for (AApexTrafficCar* A : Cars)
	{
		if (!A || !A->IsActiveTraffic() || A->IsSmashed())
		{
			continue;
		}
		const float DistA = A->GetTrackDistance();
		const float LaneA = A->GetTargetLane();

		// Nearest car ahead in our lane.
		const AApexTrafficCar* Leader = nullptr;
		float LeaderGap = TNumericLimits<float>::Max();
		for (const AApexTrafficCar* B : Cars)
		{
			if (!B || B == A || !B->IsActiveTraffic() || B->IsSmashed())
			{
				continue;
			}
			const bool bSameLane = FMath::Abs(B->GetLateralOffset() - LaneA) < 220.f || FMath::Abs(B->GetTargetLane() - LaneA) < 50.f;
			if (!bSameLane)
			{
				continue;
			}
			const float Gap = SignedWrap(B->GetTrackDistance() - DistA);
			if (Gap > 0.f && Gap < LeaderGap)
			{
				LeaderGap = Gap;
				Leader = B;
			}
		}

		// A racer stuck on the bumper: after a second the civilian clears off at nearly twice its pace, and whoever is in front of it
		// too. Three rivals side by side behind one van drove 16 s at 90 km/h, and the leader was 800 m away after it.
		bool bTailed = false;
		for (const FRacer& R : Tails)
		{
			const float Behind = SignedWrap(DistA - R.Dist);
			bTailed |= Behind > 0.f && Behind < 3400.f && FMath::Abs(R.Lateral - A->GetLateralOffset()) < 260.f && R.Speed < A->GetCurrentSpeedCms() + 900.f;
		}
		A->Press(bTailed ? DeltaSeconds : -0.5f * DeltaSeconds);
		if (A->IsHurrying() && Leader && LeaderGap < 4500.f) { const_cast<AApexTrafficCar*>(Leader)->Press(3.f * DeltaSeconds); }

		// A slow or standing racer in the lane: brake for it, and go round it if there is room.
		float RacerLimit = 1.e6f;
		for (const FRacer& R : Racers)
		{
			const float Gap = SignedWrap(R.Dist - DistA) - A->GetHalfExtent().X - 500.f;
			if (Gap < -200.f || Gap > 9000.f || FMath::Min(FMath::Abs(R.Lateral - LaneA), FMath::Abs(R.Lateral - A->GetLateralOffset())) > 260.f)
			{
				continue;
			}
			RacerLimit = FMath::Min(RacerLimit, FMath::Sqrt(R.Speed * R.Speed + 2.f * 450.f * FMath::Max(Gap, 0.f)));
			if (!A->IsChangingLane() && Lanes.Num() > 1 && R.Speed + 600.f < A->GetCruiseSpeedCms())
			{
				const int32 Li = NearestLaneIndex(LaneA);
				for (const int32 Lj : { Li + 1, Li - 1 })
				{
					if (Lanes.IsValidIndex(Lj) && FMath::Abs(R.Lateral - Lanes[Lj]) > 280.f && IsLaneClear(DistA, Lanes[Lj], 3000.f, 2500.f, A))
					{
						A->SetTargetLane(Lanes[Lj]);
						break;
					}
				}
			}
		}
		const float YieldLimit = FMath::Min(RacerLimit, Yielding.Contains(A) ? A->GetCruiseSpeedCms() * 0.62f : 1.e6f);

		const float SafeGap = A->GetHalfExtent().X + (Leader ? Leader->GetHalfExtent().X : 0.f) + 1500.f;
		if (Leader && LeaderGap < SafeGap + 2500.f && A->GetCruiseSpeedCms() > Leader->GetCurrentSpeedCms())
		{
			// Try to pull out and pass.
			if (!A->IsChangingLane() && FMath::FRand() < DeltaSeconds * 0.8f && Lanes.Num() > 1)
			{
				const int32 Li = NearestLaneIndex(LaneA);
				const int32 FirstDir = FMath::RandBool() ? 1 : -1;
				for (int32 k = 0; k < 2; ++k)
				{
					const int32 Lj = Li + (k == 0 ? FirstDir : -FirstDir);
					if (Lanes.IsValidIndex(Lj) && IsLaneClear(DistA, Lanes[Lj], 3000.f, 2500.f, A) && LeavesLine(DistA, Lanes[Lj], A))
					{
						A->SetTargetLane(Lanes[Lj]);
						break;
					}
				}
			}
			// Otherwise tuck in behind: the tighter the gap, the more we back off.
			const float Ratio = FMath::Clamp((LeaderGap - SafeGap) / 2500.f, 0.f, 1.f);
			A->SetSpeedLimitCms(FMath::Min(YieldLimit, Leader->GetCurrentSpeedCms() * FMath::Lerp(0.85f, 1.f, Ratio) + Ratio * 300.f));
		}
		else
		{
			A->SetSpeedLimitCms(YieldLimit);
			// Occasional idle lane change keeps the flow alive (and keeps the player honest).
			if (!A->IsChangingLane() && Lanes.Num() > 1 && FMath::FRand() < DeltaSeconds * 0.03f)
			{
				const int32 Li = NearestLaneIndex(LaneA);
				const int32 Lj = Li + (FMath::RandBool() ? 1 : -1);
				if (Lanes.IsValidIndex(Lj) && IsLaneClear(DistA, Lanes[Lj], 3500.f, 3000.f, A) && LeavesLine(DistA, Lanes[Lj], A))
				{
					A->SetTargetLane(Lanes[Lj]);
				}
			}
		}
	}
}
