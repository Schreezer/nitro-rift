#include "ApexParticlePool.h"
#include "ApexTypes.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/CollisionProfile.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/Actor.h"
#include "Math/RotationMatrix.h"

namespace
{
	FORCEINLINE float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	// Sparks: what an exposure of 1/90 s draws, held to a hair on the 1040-line picture so none turns into a surfboard at the lens.
	constexpr float GExposure = 0.011f;
	constexpr float GStreakMinLines = 2.5f;      // the card's soft profile shows about half of this: thinner breaks up into dots
	constexpr float GStreakMaxLines = 3.8f;
	constexpr float GStreakMaxLength = 62.f;
	constexpr float GFlashMaxLines = 95.f;
}

bool UApexParticlePool::Init(AActor* Owner, UStaticMesh* Mesh, UMaterialInterface* Material, int32 Capacity, bool bMaterialReadsCustomData, FName DebugName, int32 NumCustomFloats)
{
	Release();
	if (!Owner || !Mesh || Capacity <= 0)
	{
		return false;
	}

	UInstancedStaticMeshComponent* NewISM = NewObject<UInstancedStaticMeshComponent>(
		Owner, MakeUniqueObjectName(Owner, UInstancedStaticMeshComponent::StaticClass(), DebugName));
	if (!NewISM)
	{
		return false;
	}
	ISM = NewISM;
	bOpacityFromCustomData = bMaterialReadsCustomData;
	CustomFloats = FMath::Clamp(NumCustomFloats, 4, 6);

	// Cheap, purely visual instances: no collision, no shadows, not part of Lumen / distance fields / RT.
	NewISM->SetMobility(EComponentMobility::Movable);
	NewISM->SetUsingAbsoluteLocation(true);
	NewISM->SetUsingAbsoluteRotation(true);
	NewISM->SetUsingAbsoluteScale(true);
	NewISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NewISM->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	NewISM->SetGenerateOverlapEvents(false);
	NewISM->SetCanEverAffectNavigation(false);
	NewISM->CastShadow = false;
	NewISM->bCastDynamicShadow = false;
	NewISM->bReceivesDecals = false;
	NewISM->bAffectDistanceFieldLighting = false;
	NewISM->bAffectDynamicIndirectLighting = false;
	NewISM->bVisibleInRayTracing = false;              // UE-API-CHECK: member still public on UPrimitiveComponent in 5.8
	NewISM->SetStaticMesh(Mesh);
	if (Material)
	{
		NewISM->SetMaterial(0, Material);
	}
	MID = Cast<UMaterialInstanceDynamic>(Material);
	NewISM->SetNumCustomDataFloats(CustomFloats);      // R, G, B, Opacity (+ atlas row and life, roll)
	NewISM->SetVisibility(false);
	bVisible = false;

	if (USceneComponent* Root = Owner->GetRootComponent())
	{
		NewISM->SetupAttachment(Root);                 // tidy hierarchy; absolute flags keep it at the origin
	}
	NewISM->RegisterComponent();
	NewISM->SetWorldTransform(FTransform::Identity);   // instance space == world space
	Owner->AddInstanceComponent(NewISM);

	const FTransform Parked(FQuat::Identity, Owner->GetActorLocation(), FVector::ZeroVector);
	Particles.SetNum(Capacity);
	Transforms.Init(Parked, Capacity);
	NewISM->AddInstances(Transforms, /*bShouldReturnIndices*/ false); // UE-API-CHECK: AddInstances(const TArray<FTransform>&, bool, bool bWorldSpace=false, ...) in 5.8

	Cursor = 0;
	NumAlive = 0;
	bNeedsFlush = false;
	return true;
}

void UApexParticlePool::Release()
{
	if (ISM)
	{
		ISM->DestroyComponent();
		ISM = nullptr;
	}
	MID = nullptr;
	Particles.Reset();
	Transforms.Reset();
	NumAlive = 0;
	Cursor = 0;
	bNeedsFlush = false;
	bVisible = false;
}

void UApexParticlePool::SetVisible(bool bNewVisible)
{
	if (ISM && bVisible != bNewVisible)
	{
		bVisible = bNewVisible;
		ISM->SetVisibility(bNewVisible);
	}
}

void UApexParticlePool::SetMaterialColor(const FLinearColor& Color)
{
	if (MID)
	{
		MID->SetVectorParameterValue(ApexConst::ParamColor, Color);
	}
}

void UApexParticlePool::SetMaterialScalar(FName Param, float Value)
{
	if (MID)
	{
		MID->SetScalarParameterValue(Param, Value);
	}
}

void UApexParticlePool::Clear()
{
	for (FApexParticle& P : Particles)
	{
		P.bAlive = false;
	}
	NumAlive = 0;
	bNeedsFlush = Particles.Num() > 0;
}

int32 UApexParticlePool::Spawn(const FApexParticleSpawn& S)
{
	const int32 Cap = Particles.Num();
	if (!ISM || Cap == 0 || S.Life <= 0.f)
	{
		return INDEX_NONE;
	}

	// Look a little ahead of the ring cursor for a free slot; otherwise recycle the cursor slot
	// (approximately the oldest particle).
	int32 Slot = Cursor;
	for (int32 Probe = 0; Probe < 16; ++Probe)
	{
		const int32 Candidate = (Cursor + Probe) % Cap;
		if (!Particles[Candidate].bAlive)
		{
			Slot = Candidate;
			break;
		}
	}
	Cursor = (Slot + 1) % Cap;

	FApexParticle& P = Particles[Slot];
	if (!P.bAlive)
	{
		++NumAlive;
	}
	P.bAlive = true;
	P.Pos = S.Location;
	P.Vel = S.Velocity;
	P.Rot = S.Rotation;
	P.SpinAxis = S.SpinAxis.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	P.SpinRad = FMath::DegreesToRadians(S.SpinDegPerSec);
	P.Color = S.Color;
	P.Age = 0.f;
	P.Life = S.Life;
	P.Size0 = S.Size0;
	P.Size1 = S.Size1;
	P.Aspect = S.Aspect;
	P.Stretch = S.StretchPerSpeed;
	P.GravityZ = S.GravityZ;
	P.Drag = S.Drag;
	P.GroundZ = S.GroundZ;
	P.GroundSlope = S.GroundSlope;
	P.Anchor = FVector2D(S.Location.X, S.Location.Y);
	P.Angle = 0.f;
	P.bResting = false;
	P.Bounce = S.Bounce;
	P.RollRad = S.RollRad;
	P.Variant = S.Variant;
	P.FadeIn = S.FadeIn;
	P.FadeOut = S.FadeOut;
	P.Align = S.Align;

	const float Data[6] = { S.Color.R, S.Color.G, S.Color.B, bOpacityFromCustomData ? 0.f : S.Color.A, (float)S.Variant, S.RollRad };
	ISM->SetCustomData(Slot, TArrayView<const float>(Data, CustomFloats), false); // UE-API-CHECK: SetCustomData(int32, TArrayView<const float>, bool)

	bNeedsFlush = true;
	SetVisible(true);
	return Slot;
}

void UApexParticlePool::Tick(float DeltaTime, const FVector& ParkLocation)
{
	if (!ISM || (NumAlive == 0 && !bNeedsFlush))
	{
		return;
	}
	const float Dt = FMath::Clamp(DeltaTime, 0.f, 0.05f);
	const FTransform Parked(FQuat::Identity, ParkLocation, FVector::ZeroVector);
	const int32 Cap = Particles.Num();
	int32 Alive = 0;

	for (int32 i = 0; i < Cap; ++i)
	{
		FApexParticle& P = Particles[i];
		if (!P.bAlive)
		{
			Transforms[i] = Parked;
			continue;
		}
		P.Age += Dt;
		if (P.Age >= P.Life)
		{
			P.bAlive = false;
			Transforms[i] = Parked;
			continue;
		}
		++Alive;

		// --- integrate ---
		P.Vel.Z += P.GravityZ * Dt;
		if (P.Drag > 0.f)
		{
			P.Vel *= 1.f / (1.f + P.Drag * Dt);
		}
		P.Pos += P.Vel * Dt;
		const bool bPanel = bModelledDebris && P.Align == EApexParticleAlign::Tumble;
		const float Ground = P.GroundZ + (float)(P.GroundSlope.X * (P.Pos.X - P.Anchor.X) + P.GroundSlope.Y * (P.Pos.Y - P.Anchor.Y))
			+ (bPanel ? P.Size0 * (P.bResting ? 0.04f : 0.14f) : 0.f);
		P.Angle += P.SpinRad * Dt;
		if (P.Pos.Z < Ground)
		{
			P.Pos.Z = Ground;
			if (P.Vel.Z < 0.f)
			{
				if (bPanel && P.Vel.Z > -140.f)
				{
					P.bResting = true;      // too tired to bounce: it slides flat to a stop
					P.Rot = P.Rot * FQuat(P.SpinAxis, P.Angle);
					P.Angle = P.SpinRad = 0.f;
				}
				P.Vel.Z = P.bResting ? 0.f : -P.Vel.Z * P.Bounce;
				if (!P.bResting)
				{
					const float Keep = P.Align == EApexParticleAlign::Streak ? 0.85f : 0.7f;
					P.Vel.X *= Keep;
					P.Vel.Y *= Keep;
					P.SpinRad *= 0.7f;
				}
			}
		}
		if (P.bResting)
		{
			const float Slow = 1.f / (1.f + 2.6f * Dt);
			P.Vel.X *= Slow;
			P.Vel.Y *= Slow;
			const FVector Up = P.Rot.GetAxisZ();
			const FQuat Flat = FQuat::FindBetweenNormals(Up, Up.Z >= 0.f ? FVector::UpVector : -FVector::UpVector) * P.Rot;
			P.Rot = FQuat::Slerp(P.Rot, Flat, FMath::Min(1.f, 14.f * Dt));
		}

		// --- size / fade over life ---
		const float U = P.Age / P.Life;
		const float Grow = 1.f - (1.f - U) * (1.f - U);
		const float Size = FMath::Lerp(P.Size0, P.Size1, Grow);
		const float FadeInK = P.FadeIn > 0.f ? Smooth01(U / P.FadeIn) : 1.f;
		const float FadeOutK = P.FadeOut > 0.f ? Smooth01((1.f - U) / P.FadeOut) : 1.f;
		const float Fade = FadeInK * FadeOutK;
		const float ScaleFade = bOpacityFromCustomData ? FMath::Max(FadeInK, 0.35f) * (0.5f + 0.5f * FadeOutK) : Fade;

		const float W = FMath::Max(Size * ScaleFade * 0.01f, 0.f);
		float L = W * P.Aspect;

		FQuat Q;
		switch (P.Align)
		{
		case EApexParticleAlign::Velocity:
		{
			const float Speed = P.Vel.Size();
			if (Speed > 1.f)
			{
				P.Rot = FQuat::FindBetweenNormals(FVector::ForwardVector, P.Vel / Speed);
				L += Speed * P.Stretch * 0.01f * ScaleFade;
			}
			Q = P.Rot;
			break;
		}
		case EApexParticleAlign::Fixed:
			// Ribbons and skid marks are laid end to end: they may grow thin while they fade, but a piece that got shorter
			// would turn the line into dashes.
			if (bOpacityFromCustomData) { L = P.Size0 * P.Aspect * 0.01f; }
			Q = P.Rot;
			break;
		case EApexParticleAlign::Camera:
		{
			// Card axes: Z to the lens, X to the right on screen, Y down the screen (the plane's V).
			const FVector ToEye = (ViewEye - P.Pos).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
			const float Roll = P.RollRad + P.SpinRad * P.Age;
			Q = FRotationMatrix::MakeFromZY(ToEye, -ViewUp).ToQuat() * FQuat(FVector::UpVector, Roll);
			if (CustomFloats < 6)
			{
				L = FMath::Min(L, GFlashMaxLines * (float)FVector::Dist(ViewEye, P.Pos) / ViewLines * 0.01f);
				Transforms[i] = FTransform(Q, P.Pos, FVector(L, L, 1.f));
				ISM->SetCustomDataValue(i, 3, P.Color.A * Fade, false);
				continue;
			}
			{
				ISM->SetCustomDataValue(i, 4, (float)P.Variant + FMath::Min(U, 0.999f), false);
				ISM->SetCustomDataValue(i, 5, Roll, false);
			}
			break;
		}
		case EApexParticleAlign::Streak:
		{
			const FVector ToEye = ViewEye - P.Pos;
			const float Dist = FMath::Max((float)ToEye.Size(), 1.f);
			const FVector E = ToEye / Dist;
			const FVector Rel = P.Vel - ViewVel;                       // the lens travels too: this is what smears
			const float Speed = FMath::Max((float)Rel.Size(), 1.f);
			const FVector Dir = Rel / Speed;
			const float LineCm = Dist / ViewLines;                     // one picture line at that distance
			const float Across = Speed * (float)(Dir - E * FVector::DotProduct(Dir, E)).Size();
			float Length = Speed * GExposure;
			const float Drawn = Across * GExposure / LineCm;
			if (Drawn > GStreakMaxLength) { Length *= GStreakMaxLength / Drawn; }
			const float Wide = FMath::Clamp(P.Size0, GStreakMinLines * LineCm, GStreakMaxLines * LineCm);
			// Moving along with us, or away down the lens, it is still a thin streak on the picture and not a drop. (Water and glass: a short dash.)
			const bool bFire = P.Color.B < 1.5f || P.Color.B > 1.6f;
			Length = FMath::Max(Length, Wide * (bFire ? 9.f : 4.f) / FMath::Max(Across / Speed, 0.3f));
			const FVector Side = FVector::CrossProduct(E, Dir).GetSafeNormal(UE_SMALL_NUMBER, ViewUp);
			Q = FRotationMatrix::MakeFromXY(Dir, Side).ToQuat();
			Transforms[i] = FTransform(Q, P.Pos - Dir * (Length * 0.44f), FVector(Length * 0.01f, Wide * 0.01f, 1.f));
			ISM->SetCustomDataValue(i, 0, P.Color.R * (1.f - 0.8f * U), false);
			// Far sparks are thinner than a line: dimmer instead. Right at the lens they go out.
			ISM->SetCustomDataValue(i, 3, P.Color.A * Fade * FMath::Clamp(P.Size0 / Wide, 0.3f, 1.f) * FMath::Clamp((Dist - 70.f) / 160.f, 0.f, 1.f), false);
			continue;
		}
		case EApexParticleAlign::Tumble:
		default:
			Q = P.Angle != 0.f ? P.Rot * FQuat(P.SpinAxis, P.Angle) : P.Rot;
			break;
		}

		// Tumbling pieces are torn sheet metal, not dice: flat, and each a little different.
		if (bPanel && FVector::DistSquared(ViewEye, P.Pos) < FMath::Square(260.f))
		{
			Transforms[i] = Parked;      // a door at the lens would cover the road
			continue;
		}
		const bool bShard = !bModelledDebris && P.Align == EApexParticleAlign::Tumble && P.Bounce > 0.f;
		Transforms[i] = FTransform(Q, P.Pos, bShard ? FVector(L, W * (0.45f + 0.35f * FMath::Frac(P.Aspect * 7.3f)), W * 0.1f) : FVector(L, W, W));

		if (bOpacityFromCustomData)
		{
			const float Far = NearFadeCm > 0.f ? Smooth01(((float)FVector::Dist(ViewEye, P.Pos) / NearFadeCm - 0.25f) / 0.75f) : 1.f;
			ISM->SetCustomDataValue(i, 3, P.Color.A * Fade * Far, false);
		}
	}

	NumAlive = Alive;
	// The write below also refreshes the bounds.
	// One batched write for the whole pool. Teleport: no motion-vector smears when a recycled slot jumps.
	// Not bMarkRenderStateDirty: that destroys and rebuilds the scene proxy every frame for every live pool (skids, smoke
	// and trails of 8 cars). The batch write already sends the instance data and
	// updates the bounds.
	ISM->BatchUpdateInstancesTransforms(0, Transforms, /*bWorldSpace*/ false, /*bMarkRenderStateDirty*/ false, /*bTeleport*/ true);
	bNeedsFlush = false;

	if (Alive == 0)
	{
		SetVisible(false);
	}
}
