#include "ApexCarGround.h"

#include "ApexCatalog.h"
#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexTypes.h"
#include "ApexVehicle.h"

#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/HitResult.h"
#include "Engine/StaticMesh.h"
#include "DynamicRHI.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MaterialShared.h"
#include "Materials/MaterialInterface.h"
#include "Math/RotationMatrix.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProceduralMeshComponent.h"
#include "StaticMeshResources.h"
#include "UObject/UObjectIterator.h"

namespace
{
	const TCHAR* GBeamMaterial = TEXT("/Game/NeonApex/Materials/Car/M_Apex_HeadlightPool.M_Apex_HeadlightPool");
	const TCHAR* GCarGroundMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_CarContact.M_Apex_CarContact");

	const FName GBoxX(TEXT("BoxX")), GBoxY(TEXT("BoxY")), GBoxZ(TEXT("BoxZ")), GOffsetX(TEXT("OffsetX")), GOffsetZ(TEXT("OffsetZ"));
	const FName GHalfL(TEXT("HalfL")), GHalfW(TEXT("HalfW"));
	const FName GFrontX(TEXT("FrontX")), GRearX(TEXT("RearX")), GFrontY(TEXT("FrontY")), GRearY(TEXT("RearY")), GTyreHalfW(TEXT("TyreHalfW"));
	const FName GHeight(TEXT("Height")), GContact(TEXT("TyreContact"));
	const FName GContactRR(TEXT("TyreContactRR"));
	const FName GGlowColor(TEXT("GlowColor")), GGlowStrength(TEXT("GlowStrength")), GTailStrength(TEXT("TailStrength"));
	const FName GBeam(TEXT("Beam")), GReach(TEXT("Reach")), GRoadPoint(TEXT("RoadPoint")), GRoadUp(TEXT("RoadUp"));

	constexpr float DecalMarginSide = 130.f;
	constexpr float DecalMarginFront = 110.f;
	constexpr float DecalMarginRear = 430.f;    // room for the tail-light streak
	constexpr float BoxHalfHeight = 42.f, BoxTop = 22.f;   // top above the road: every road bump, but under the doors
	constexpr float BeamLength = 3600.f, BeamHalfWidth = 900.f, BeamHalfDepth = 130.f;   // the material fades with height inside it

	TAutoConsoleVariable<float> CVarBeam(TEXT("apex.Car.HeadlightPool"), 1.f,
		TEXT("Brightness of the player's headlight pool on the road at night (decal, no light pass). 0 = off."));

	TAutoConsoleVariable<int32> CVarCarGround(TEXT("apex.Car.GroundDecal"), 1,
		TEXT("1 = contact shadow, mirror image, tail streaks and underglow on the road under every car. 0 hides them (A/B)."));
}

void FApexCarGroundDecal::Create(AActor* Owner, const FApexCarFootprint& InFootprint, bool bPlayer)
{
	Destroy();
	UStaticMesh* Cube = ApexAssets::LoadMesh(ApexConst::CubeMesh);
	if (!Owner || !Owner->GetRootComponent() || !Cube || !ApexAssets::HasAuthoredMaterial(GCarGroundMaterial))
	{
		return;
	}
	Footprint = InFootprint;
	MID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GCarGroundMaterial), Owner);
	if (!MID)
	{
		return;
	}
	MID->SetScalarParameterValue(GHalfL, Footprint.HalfLength);
	MID->SetScalarParameterValue(GHalfW, Footprint.HalfWidth);
	MID->SetScalarParameterValue(GFrontX, Footprint.FrontAxleX - Footprint.CentreX);
	MID->SetScalarParameterValue(GRearX, Footprint.RearAxleX - Footprint.CentreX);
	MID->SetScalarParameterValue(GFrontY, Footprint.FrontTrackY);
	MID->SetScalarParameterValue(GRearY, Footprint.RearTrackY);
	MID->SetScalarParameterValue(GTyreHalfW, Footprint.TyreHalfWidth);
	MID->SetScalarParameterValue(TEXT("BodyZ"), Footprint.BodyHeight);
	MID->SetScalarParameterValue(TEXT("LampY"), Footprint.LampY > 0.f ? Footprint.LampY : 0.72f * Footprint.HalfWidth);
	MID->SetScalarParameterValue(TEXT("LampHalf"), Footprint.LampHalfY);
	MID->SetScalarParameterValue(TEXT("LampZ"), Footprint.LampZ);
	const AApexTrack* Track = AApexTrack::Get(Owner);
	MID->SetScalarParameterValue(TEXT("Day"), Track && !Track->GetTheme().bNight ? 1.f : 0.f);

	Decal = NewObject<UStaticMeshComponent>(Owner, MakeUniqueObjectName(Owner, UStaticMeshComponent::StaticClass(), TEXT("FX_CarGround")));
	Decal->SetMobility(EComponentMobility::Movable);
	Decal->SetStaticMesh(Cube);
	Decal->SetMaterial(0, MID);
	Decal->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Decal->SetGenerateOverlapEvents(false);
	Decal->SetCanEverAffectNavigation(false);
	Decal->SetCastShadow(false);
	Decal->bReceivesDecals = false;
	Decal->TranslucencySortPriority = bPlayer ? -40 : -50;    // under smoke, spray and glass
	Decal->SetCullDistance(26000.f);
	Decal->SetupAttachment(Owner->GetRootComponent());
	Decal->SetUsingAbsoluteLocation(true);
	Decal->SetUsingAbsoluteRotation(true);
	Decal->SetUsingAbsoluteScale(true);
	Decal->RegisterComponent();
	Owner->AddInstanceComponent(Decal);
	LastHeight = LastGlow = LastTail = LastGrow = LastRear = -1.f;
	LastContact = FVector4f(-1.f, -1.f, -1.f, -1.f);
	LastColor = FLinearColor(-1.f, -1.f, -1.f);
	bShown = true;
}

void FApexCarGroundDecal::Destroy()
{
	if (IsValid(Decal))
	{
		Decal->DestroyComponent();
	}
	for (const TWeakObjectPtr<UPrimitiveComponent>& C : ShadowOff)
	{
		if (C.IsValid()) { C->SetCastShadow(true); }
	}
	ShadowOff.Reset();
	bLeftOut = false;
	Decal = nullptr;
	MID = nullptr;
	if (IsValid(Beam))
	{
		Beam->DestroyComponent();
	}
	Beam = nullptr;
	BeamMID = nullptr;
	bBeamTried = false;
	LastBeam = LastReach = -1.f;
}

// The headlight's own spot is dimmed behind other cars and grazes the road, so from the chase camera the player drove at night
// without visible lamps. This draws the pool the beams leave on the road: no light pass, and it can never burn a car or a wall.
void FApexCarGroundDecal::UpdateBeam(const FApexCarGroundState& S, const FVector& N, const FVector& Fwd)
{
	const float Strength = S.BeamStrength * CVarBeam.GetValueOnGameThread();
	const bool bOn = bShown && Strength > 0.02f && S.BeamReach > 250.f;
	if (!Beam)
	{
		AActor* Owner = Decal->GetOwner();
		if (!bOn || bBeamTried || !Owner)
		{
			return;
		}
		bBeamTried = true;
		if (!ApexAssets::HasAuthoredMaterial(GBeamMaterial))
		{
			return;
		}
		BeamMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GBeamMaterial), Owner);
		Beam = NewObject<UDecalComponent>(Owner, MakeUniqueObjectName(Owner, UDecalComponent::StaticClass(), TEXT("FX_HeadlightPool")));
		Beam->SetupAttachment(Owner->GetRootComponent());
		Beam->SetUsingAbsoluteLocation(true);
		Beam->SetUsingAbsoluteRotation(true);
		Beam->SetUsingAbsoluteScale(true);
		Beam->DecalSize = FVector(BeamHalfDepth, BeamHalfWidth, 0.5f * BeamLength);
		Beam->SortOrder = 55;
		Beam->SetDecalMaterial(BeamMID);
		Beam->RegisterComponent();
		Owner->AddInstanceComponent(Beam);
		UE_LOG(LogApex, Log, TEXT("ApexCarGround: headlight pool on %s"), *Owner->GetName());
		bBeamShown = true;
	}
	if (bOn != bBeamShown)
	{
		Beam->SetVisibility(bOn);
		bBeamShown = bOn;
	}
	if (!bOn)
	{
		return;
	}
	Beam->SetWorldLocationAndRotation(S.GroundPoint + Fwd * (Footprint.HalfLength - 20.f + 0.5f * BeamLength), FRotationMatrix::MakeFromXZ(-N, Fwd).ToQuat());
	BeamMID->SetVectorParameterValue(GRoadPoint, FLinearColor(S.GroundPoint));
	BeamMID->SetVectorParameterValue(GRoadUp, FLinearColor(N));
	if (FMath::Abs(Strength - LastBeam) > 0.01f)
	{
		LastBeam = Strength;
		BeamMID->SetScalarParameterValue(GBeam, Strength);
	}
	if (FMath::Abs(S.BeamReach - LastReach) > 5.f)
	{
		LastReach = S.BeamReach;
		BeamMID->SetScalarParameterValue(GReach, S.BeamReach);
	}
}

void FApexCarGroundDecal::FollowLens()
{
	AActor* Owner = Decal->GetOwner();
	const APlayerController* PC = Owner && Owner->GetWorld() ? Owner->GetWorld()->GetFirstPlayerController() : nullptr;
	const bool bOut = PC && PC->HiddenActors.Contains(Owner);
	if (bOut == bLeftOut)
	{
		return;
	}
	bLeftOut = bOut;
	if (bOut)
	{
		TInlineComponentArray<UPrimitiveComponent*> Parts(Owner);
		for (UPrimitiveComponent* C : Parts)
		{
			if (C && C->CastShadow && C->IsVisible())
			{
				C->SetCastShadow(false);
				ShadowOff.Add(C);
			}
		}
		return;
	}
	for (const TWeakObjectPtr<UPrimitiveComponent>& C : ShadowOff)
	{
		if (C.IsValid()) { C->SetCastShadow(true); }
	}
	ShadowOff.Reset();
}

void FApexCarGroundDecal::Update(const FApexCarGroundState& S)
{
	if (!Decal || !MID)
	{
		return;
	}
	FollowLens();
	const bool bShow = S.bVisible && S.HeightCm < 900.f && CVarCarGround.GetValueOnGameThread() != 0;
	if (bShow != bShown)
	{
		Decal->SetVisibility(bShow);
		bShown = bShow;
	}
	const FVector N = S.GroundNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	const FVector Fwd = FVector::VectorPlaneProject(S.Forward, N).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	UpdateBeam(S, N, Fwd);
	if (!bShow)
	{
		return;
	}
	// In the air the shadow spreads, and the box grows with it. Behind the car it reaches as far as the lamps' mirror image does:
	// seen from a camera 2 m up, a lamp a metre high shines on the road a third of the way back to the viewer.
	const float Up = FMath::Clamp(S.HeightCm / 320.f, 0.f, 1.f);
	const float Grow = FMath::RoundToFloat(FMath::Lerp(0.f, 260.f, Up) / 10.f) * 10.f;
	const float Rear = FMath::RoundToFloat(FMath::Clamp(0.40f * S.ViewDistance, DecalMarginRear, 2000.f) / 40.f) * 40.f;
	if (Grow != LastGrow || Rear != LastRear)
	{
		LastGrow = Grow;
		LastRear = Rear;
		BoxHalf = FVector(Footprint.HalfLength + 0.5f * (DecalMarginFront + Rear) + Grow, Footprint.HalfWidth + DecalMarginSide + Grow, BoxHalfHeight + 0.35f * Grow);
		BoxOffset = FVector(0.5f * (DecalMarginFront - Rear), 0.f, BoxTop + 0.3f * Grow - BoxHalf.Z);      // the road may curve up out of the box's plane under a flying car
		MID->SetScalarParameterValue(GBoxX, BoxHalf.X);
		MID->SetScalarParameterValue(GBoxY, BoxHalf.Y);
		MID->SetScalarParameterValue(GBoxZ, BoxHalf.Z);
		MID->SetScalarParameterValue(GOffsetX, BoxOffset.X);
		MID->SetScalarParameterValue(GOffsetZ, BoxOffset.Z);
	}
	const FQuat Rot = FRotationMatrix::MakeFromXZ(Fwd, N).ToQuat();
	Decal->SetWorldTransform(FTransform(Rot, S.GroundPoint + Rot.RotateVector(BoxOffset), BoxHalf / 50.0));

	if (FMath::Abs(S.HeightCm - LastHeight) > 0.5f)
	{
		LastHeight = S.HeightCm;
		MID->SetScalarParameterValue(GHeight, S.HeightCm);
	}
	const FVector4f DC = S.TyreContact - LastContact;
	if (FMath::Max(FMath::Max3(FMath::Abs(DC.X), FMath::Abs(DC.Y), FMath::Abs(DC.Z)), FMath::Abs(DC.W)) > 0.02f)
	{
		LastContact = S.TyreContact;
		// Vector parameters reach the HLSL as RGB, so the fourth wheel has its own scalar.
		MID->SetVectorParameterValue(GContact, FLinearColor(S.TyreContact.X, S.TyreContact.Y, S.TyreContact.Z, 1.f));
		MID->SetScalarParameterValue(GContactRR, S.TyreContact.W);
	}
	if (!S.Glow.Equals(LastColor, 0.01f))
	{
		LastColor = S.Glow;
		MID->SetVectorParameterValue(GGlowColor, S.Glow);
	}
	if (FMath::Abs(S.GlowStrength - LastGlow) > 0.01f)
	{
		LastGlow = S.GlowStrength;
		MID->SetScalarParameterValue(GGlowStrength, S.GlowStrength);
	}
	if (FMath::Abs(S.TailStrength - LastTail) > 0.01f)
	{
		LastTail = S.TailStrength;
		MID->SetScalarParameterValue(GTailStrength, S.TailStrength);
	}
}

float ApexCarStance::TyreBottom(const AActor* Car, float Fallback)
{
	if (!Car)
	{
		return Fallback;
	}
	const FVector Up = Car->GetActorUpVector(), Origin = Car->GetActorLocation();
	float Low = -1.f;
	TInlineComponentArray<UStaticMeshComponent*> Meshes(Car);
	for (const UStaticMeshComponent* M : Meshes)
	{
		if (!M || !M->GetStaticMesh() || !M->IsRegistered() || !M->IsVisible() || M->IsA<UInstancedStaticMeshComponent>() || !M->GetStaticMesh()->GetName().Contains(TEXT("Wheel")))
		{
			continue;
		}
		// Wheel meshes: axle = Y, pivot at the hub, round. Their own box, which does not turn, gives the radius.
		const FBox B = M->GetStaticMesh()->GetBoundingBox();
		const FTransform& X = M->GetComponentTransform();
		const FVector S = X.GetScale3D().GetAbs();
		const float R = 0.25f * (float)((B.GetSize().X * S.X) + (B.GetSize().Z * S.Z));
		const float AN = FMath::Abs((float)FVector::DotProduct(X.GetRotation().GetRightVector(), Up));
		const FVector Hub = X.TransformPosition(FVector(0.0, B.GetCenter().Y, 0.0));
		Low = FMath::Max(Low, R * FMath::Sqrt(FMath::Max(0.f, 1.f - AN * AN)) + 0.2f * (float)(B.GetSize().Y * S.Y) * AN - (float)FVector::DotProduct(Hub - Origin, Up));
	}
	return Low > 0.f ? Low : Fallback;
}

// =====================================================================================================
// -ApexGroundLog
// =====================================================================================================
namespace ApexGroundLog
{
	namespace
	{
		/** Rotational silhouette of a wheel mesh: for each lateral slice y, the largest radius (cm, mesh space, axle = Y). */
		struct FTyreProfile
		{
			TArray<FVector2f> Rim;     // (y, radius)
			float MaxRadius = 0.f;
		};
		TMap<const UStaticMesh*, FTyreProfile> Profiles;

		const FTyreProfile& GetProfile(const UStaticMesh* Mesh, bool bAxleZ)
		{
			if (const FTyreProfile* P = Profiles.Find(Mesh))
			{
				return *P;
			}
			FTyreProfile& P = Profiles.Add(Mesh);
			const FStaticMeshRenderData* RD = Mesh->GetRenderData();
			if (RD && RD->LODResources.Num() > 0)
			{
				const FPositionVertexBuffer& VB = RD->LODResources[0].VertexBuffers.PositionVertexBuffer;
				TMap<int32, FVector2f> Bins;
				for (uint32 i = 0; i < VB.GetNumVertices(); ++i)
				{
					const FVector3f P0 = VB.VertexPosition(i);
					const FVector3f V = bAxleZ ? FVector3f(P0.X, P0.Z, P0.Y) : P0;
					const float R = FMath::Sqrt(V.X * V.X + V.Z * V.Z);
					FVector2f& B = Bins.FindOrAdd(FMath::RoundToInt(V.Y), FVector2f(V.Y, 0.f));
					if (R > B.Y) { B = FVector2f(V.Y, R); }
					P.MaxRadius = FMath::Max(P.MaxRadius, R);
				}
				Bins.GenerateValueArray(P.Rim);
			}
			UE_LOG(LogApex, Log, TEXT("ApexGround: wheel mesh %s rendered radius %.2f cm (%d slices)"), *Mesh->GetName(), P.MaxRadius, P.Rim.Num());
			return P;
		}

		struct FSeries
		{
			TArray<float> V;
			void Add(float X) { V.Add(X); }
			FString Text() 
			{
				if (V.Num() == 0) { return TEXT("n 0"); }
				V.Sort();
				auto P = [this](float Q) { return V[FMath::Clamp(FMath::RoundToInt(Q * (V.Num() - 1)), 0, V.Num() - 1)]; };
				int32 Float1 = 0, Sink1 = 0;
				for (float X : V) { Float1 += X > 1.f; Sink1 += X < -1.f; }
				return FString::Printf(TEXT("n %6d | min %6.2f p1 %6.2f p10 %6.2f p50 %6.2f p90 %6.2f p99 %6.2f max %6.2f | >+1 cm %5.1f%%  <-1 cm %5.1f%%"),
					V.Num(), V[0], P(0.01f), P(0.1f), P(0.5f), P(0.9f), P(0.99f), V.Last(), 100.f * Float1 / V.Num(), 100.f * Sink1 / V.Num());
			}
		};
		TMap<FString, FSeries> Series;
		TMap<FString, FSeries> Offsets;    // visible surface minus collision, per component kind
		double LastFlush = 0.0, LastDeep = 0.0;
		uint32 Counter = 0;

		bool RayTri(const FVector& O, const FVector& D, const FVector& A, const FVector& B, const FVector& C, double& OutT)
		{
			const FVector E1 = B - A, E2 = C - A;
			const FVector P = FVector::CrossProduct(D, E2);
			const double Det = FVector::DotProduct(E1, P);
			if (FMath::Abs(Det) < 1e-9) { return false; }
			const double Inv = 1.0 / Det;
			const FVector T = O - A;
			const double U = FVector::DotProduct(T, P) * Inv;
			if (U < 0.0 || U > 1.0) { return false; }
			const FVector Q = FVector::CrossProduct(T, E1);
			const double V = FVector::DotProduct(D, Q) * Inv;
			if (V < 0.0 || U + V > 1.0) { return false; }
			OutT = FVector::DotProduct(E2, Q) * Inv;
			return OutT >= 0.0;
		}

		/** Nearest rendered triangle of a procedural mesh along the ray (all visible sections, colliding or not). */
		bool RayProcMesh(UProceduralMeshComponent* PMC, const FVector& O, const FVector& D, double MaxT, double& BestT)
		{
			const FTransform& X = PMC->GetComponentTransform();
			const FVector LO = X.InverseTransformPosition(O);
			const FVector LD = X.InverseTransformVector(D);
			bool bAny = false;
			for (int32 s = 0; s < PMC->GetNumSections(); ++s)
			{
				const FProcMeshSection* Sec = PMC->GetProcMeshSection(s);
				if (!Sec || !Sec->bSectionVisible) { continue; }
				for (int32 i = 0; i + 2 < Sec->ProcIndexBuffer.Num(); i += 3)
				{
					double T;
					if (RayTri(LO, LD, Sec->ProcVertexBuffer[Sec->ProcIndexBuffer[i]].Position, Sec->ProcVertexBuffer[Sec->ProcIndexBuffer[i + 1]].Position,
						Sec->ProcVertexBuffer[Sec->ProcIndexBuffer[i + 2]].Position, T) && T < MaxT && T < BestT)
					{
						BestT = T;
						bAny = true;
					}
				}
			}
			return bAny;
		}

		bool RayStaticMesh(const UStaticMesh* Mesh, const FTransform& X, const FVector& O, const FVector& D, double MaxT, double& BestT)
		{
			const FStaticMeshRenderData* RD = Mesh ? Mesh->GetRenderData() : nullptr;
			if (!RD || RD->LODResources.Num() == 0) { return false; }
			const FVector LO = X.InverseTransformPosition(O);
			const FVector LD = X.InverseTransformVector(D);
			const FBox LB = Mesh->GetBoundingBox().ExpandBy(1.0);
			if (!FMath::LineBoxIntersection(LB, LO, LO + LD * MaxT, LD * MaxT)) { return false; }
			const FStaticMeshLODResources& L = RD->LODResources[0];
			const FPositionVertexBuffer& VB = L.VertexBuffers.PositionVertexBuffer;
			const FIndexArrayView IB = L.IndexBuffer.GetArrayView();
			bool bAny = false;
			for (int32 i = 0; i + 2 < IB.Num(); i += 3)
			{
				double T;
				if (RayTri(LO, LD, FVector(VB.VertexPosition(IB[i])), FVector(VB.VertexPosition(IB[i + 1])), FVector(VB.VertexPosition(IB[i + 2])), T)
					&& T < MaxT && T < BestT)
				{
					BestT = T;
					bAny = true;
				}
			}
			return bAny;
		}

		bool IsCar(const AActor* A)
		{
			return A && (A->IsA<AApexVehicle>() || A->IsA<AApexTrafficCar>());
		}

		/** Slow: every rendered mesh in the world that the ray can hit. Finds visible overlays without collision. */
		bool RayWorld(UWorld* World, const FVector& O, const FVector& D, double MaxT, double& BestT, FString& OutName)
		{
			bool bAny = false;
			for (TObjectIterator<UMeshComponent> It; It; ++It)
			{
				UMeshComponent* C = *It;
				if (C->GetWorld() != World || !C->IsRegistered() || !C->IsVisible() || C->bHiddenInGame || IsCar(C->GetOwner())) { continue; }
				if (!FMath::LineBoxIntersection(C->Bounds.GetBox(), O, O + D * MaxT, D * MaxT)) { continue; }
				if (const UMaterialInterface* M = C->GetMaterial(0))
				{
					const UMaterial* Base = M->GetMaterial();
					if (Base && (Base->MaterialDomain == MD_DeferredDecal || IsTranslucentBlendMode(M->GetBlendMode()))) { continue; }
				}
				const double Before = BestT;
				if (UProceduralMeshComponent* PMC = Cast<UProceduralMeshComponent>(C))
				{
					RayProcMesh(PMC, O, D, MaxT, BestT);
				}
				else if (UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(C))
				{
					const float R = ISM->GetStaticMesh() ? ISM->GetStaticMesh()->GetBounds().SphereRadius : 0.f;
					const FVector Mid = O + D * (MaxT * 0.5);
					for (int32 i = 0; i < ISM->GetInstanceCount(); ++i)
					{
						FTransform X;
						if (!ISM->GetInstanceTransform(i, X, true)) { continue; }
						if (FVector::DistSquared(X.TransformPosition(ISM->GetStaticMesh()->GetBounds().Origin), Mid) > FMath::Square(R * X.GetMaximumAxisScale() + MaxT)) { continue; }
						RayStaticMesh(ISM->GetStaticMesh(), X, O, D, MaxT, BestT);
					}
				}
				else if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(C))
				{
					RayStaticMesh(SMC->GetStaticMesh(), SMC->GetComponentTransform(), O, D, MaxT, BestT);
				}
				if (BestT < Before)
				{
					bAny = true;
					const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(C);
					OutName = SMC && SMC->GetStaticMesh() ? SMC->GetStaticMesh()->GetName() : C->GetName();
				}
			}
			return bAny;
		}

		FString Strip(FString S)
		{
			while (S.Len() > 0 && (FChar::IsDigit(S[S.Len() - 1]) || S[S.Len() - 1] == TEXT('_'))) { S.LeftChopInline(1); }
			return S;
		}
	}

	bool IsOn()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexGroundLog"));
		return b;
	}

	void SampleWheel(const FCarSample& Car, int32 Wheel, const UStaticMeshComponent* Tyre, bool bWheelGrounded, bool bAxleZ)
	{
		if (!Tyre || !Tyre->GetStaticMesh() || !Car.Car) { return; }
		// Every car every 5th frame (staggered): enough for percentiles without turning the run into a slide show.
		if (((GFrameCounter + GetTypeHash(Car.Car->GetFName())) % 5) != 0) { return; }
		UWorld* World = Car.Car->GetWorld();
		const FTransform& X = Tyre->GetComponentTransform();
		const FVector Hub = X.GetLocation();

		FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexGroundLog), /*bTraceComplex*/ false, Car.Car);
		FHitResult Hit;
		const FVector Up = Car.Car->GetActorUpVector();
		if (!World->LineTraceSingleByChannel(Hit, Hub + Up * 25.f, Hub - Up * 250.f, ECC_Visibility, Q) || IsCar(Hit.GetActor())) { return; }
		const FVector N = Hit.ImpactNormal;
		const FVector P = Hit.ImpactPoint;

		// Lowest point of the rendered tyre against that plane.
		const FVector Sc = X.GetScale3D();
		const FVector Axle = X.GetRotation().RotateVector(bAxleZ ? FVector::UpVector : FVector::RightVector);
		const float AN = (float)FVector::DotProduct(Axle, N);
		const float SinA = FMath::Sqrt(FMath::Max(0.f, 1.f - AN * AN));
		float Support = 0.f;
		const FTyreProfile& Prof = GetProfile(Tyre->GetStaticMesh(), bAxleZ);
		for (const FVector2f& B : Prof.Rim)
		{
			Support = FMath::Max(Support, -B.X * (float)(bAxleZ ? Sc.Z : Sc.Y) * AN + B.Y * (float)FMath::Abs(Sc.X) * SinA);
		}
		const float GapCollision = (float)FVector::DotProduct(Hub - P, N) - Support;

		// The rendered surface under the same hub, along the same normal.
		float VisibleOffset = 0.f;   // + = the visible road is above the collision
		const FVector O = P + N * 60.f;
		double T = 1.0e9;
		bool bVisible = false;
		if (UProceduralMeshComponent* PMC = Cast<UProceduralMeshComponent>(Hit.GetComponent()))
		{
			bVisible = RayProcMesh(PMC, O, -N, 140.0, T);
		}
		else if (UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(Hit.GetComponent()))
		{
			FTransform IX;
			if (Hit.Item != INDEX_NONE && ISM->GetInstanceTransform(Hit.Item, IX, true)) { bVisible = RayStaticMesh(ISM->GetStaticMesh(), IX, O, -N, 140.0, T); }
		}
		else if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Hit.GetComponent()))
		{
			bVisible = RayStaticMesh(SMC->GetStaticMesh(), SMC->GetComponentTransform(), O, -N, 140.0, T);
		}
		const UStaticMeshComponent* HitSM = Cast<UStaticMeshComponent>(Hit.GetComponent());
		const FString Surface = HitSM && HitSM->GetStaticMesh() ? HitSM->GetStaticMesh()->GetName() : Strip(Hit.GetComponent() ? Hit.GetComponent()->GetName() : TEXT("?"));
		if (bVisible)
		{
			VisibleOffset = 60.f - (float)T;
			Offsets.FindOrAdd(TEXT("visible-collision ") + Surface).Add(VisibleOffset);
		}
		else
		{
			Offsets.FindOrAdd(TEXT("NO VISIBLE TRIANGLE under ") + Surface).Add(0.f);
		}
		const float Gap = GapCollision - VisibleOffset;

		// Twice a second, one wheel: anything visible lying on top of the road (overlays without collision)?
		const double Now = FPlatformTime::Seconds();
		if (Now - LastDeep > 0.5 && bWheelGrounded)
		{
			LastDeep = Now;
			double T2 = 1.0e9;
			FString Name;
			if (RayWorld(World, O, -N, 140.0, T2, Name))
			{
				const float Over = 60.f - (float)T2 - VisibleOffset;
				Offsets.FindOrAdd(TEXT("overlay above road: ") + (Over > 0.05f ? Strip(Name) : FString(TEXT("none")))).Add(Over);
			}
		}

		const TCHAR* Stance = Car.bOldStance ? TEXT("old") : TEXT("new");
		const FString Base = FString::Printf(TEXT("%s %-7s"), Stance, Car.Kind);
		if (!Car.bGrounded || !bWheelGrounded)
		{
			Series.FindOrAdd(Base + TEXT(" wheel off the ground")).Add(Gap);
			return;
		}
		Series.FindOrAdd(Base + TEXT(" all grounded")).Add(Gap);
		const int32 Band = FMath::Min(FMath::FloorToInt(Car.SpeedKmh / 100.f), 4);
		Series.FindOrAdd(Base + FString::Printf(TEXT(" %d-%d km/h"), Band * 100, Band * 100 + 100)).Add(Gap);
		if (Car.bNitro) { Series.FindOrAdd(Base + TEXT(" nitro")).Add(Gap); }
		if (Car.bBraking) { Series.FindOrAdd(Base + TEXT(" braking")).Add(Gap); }
		if (Car.bLanding) { Series.FindOrAdd(Base + TEXT(" <1 s after landing")).Add(Gap); }
		if (Car.bDrifting) { Series.FindOrAdd(Base + TEXT(" drifting")).Add(Gap); }
		if (!Surface.StartsWith(TEXT("RoadChunk"))) { Series.FindOrAdd(Base + TEXT(" on ") + Surface).Add(Gap); }
		(void)Wheel;
	}

	void SampleCar(const FCarSample& Car)
	{
		if (!Car.Car || ((GFrameCounter + GetTypeHash(Car.Car->GetFName())) % 5) != 0) { return; }
		if (Car.bGrounded)
		{
			const FString Base = FString::Printf(TEXT("%s %-7s"), Car.bOldStance ? TEXT("old") : TEXT("new"), Car.Kind);
			Series.FindOrAdd(Base + TEXT(" [body lift]")).Add(Car.BodyLift);
			Series.FindOrAdd(Base + TEXT(" [floor clearance]")).Add(Car.ShellClearance);
			Series.FindOrAdd(Base + TEXT(" [wheels at MaxDrop]")).Add((float)Car.NumClampedLow);
			Series.FindOrAdd(Base + TEXT(" [wheels at MaxRaise]")).Add((float)Car.NumClampedHigh);
		}
		++Counter;
	}

	void Flush(const UObject* WorldContext, bool bForce)
	{
		const double Now = FPlatformTime::Seconds();
		if (LastFlush == 0.0) { LastFlush = Now; }
		if ((!bForce && Now - LastFlush < 15.0) || Series.Num() == 0) { return; }
		LastFlush = Now;
		// Cumulative over the run (not reset): the last block is the result.
		UE_LOG(LogApex, Log, TEXT("ApexGround: ---- rendered tyre to rendered road, cm (+ = floating, - = sunk) ----"));
		Series.KeySort(TLess<FString>());
		for (TPair<FString, FSeries>& S : Series) { UE_LOG(LogApex, Log, TEXT("ApexGround: %-44s %s"), *S.Key, *S.Value.Text()); }
		Offsets.KeySort(TLess<FString>());
		for (TPair<FString, FSeries>& S : Offsets) { UE_LOG(LogApex, Log, TEXT("ApexGround: %-60s %s"), *S.Key, *S.Value.Text()); }
		(void)WorldContext;
	}
}

namespace ApexCarAB
{
	bool IsOn()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexCarAB"));
		return b;
	}

	void DumpTranslucent(const AActor* Car)
	{
		static const bool bOn = FParse::Param(FCommandLine::Get(), TEXT("ApexTranslucentDump"));
		static double Next = 20.0;
		if (!bOn || !Car || !Car->GetWorld() || Car->GetWorld()->GetTimeSeconds() < Next) { return; }
		Next += 8.0;
		const FVector P = Car->GetActorLocation();
		UE_LOG(LogApex, Log, TEXT("ApexTranslucent: ---- t %.0f"), Car->GetWorld()->GetTimeSeconds());
		for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
		{
			const UPrimitiveComponent* C = *It;
			if (C->GetWorld() != Car->GetWorld() || !C->IsRegistered() || !C->IsVisible() || C->bHiddenInGame) { continue; }
			if (C->GetOwner() && C->GetOwner()->IsHidden()) { continue; }
			if (C->Bounds.ComputeSquaredDistanceFromBoxToPoint(P) > FMath::Square(900.0)) { continue; }
			for (int32 i = 0; i < C->GetNumMaterials(); ++i)
			{
				const UMaterialInterface* M = C->GetMaterial(i);
				if (!M || !IsTranslucentBlendMode(M->GetBlendMode()) || M->GetMaterial()->MaterialDomain != MD_Surface) { continue; }
				UE_LOG(LogApex, Log, TEXT("ApexTranslucent: %s / %s slot %d %s r %.0f at %s"), *GetNameSafe(C->GetOwner()), *C->GetName(), i,
					*GetNameSafe(M->GetBlendMode() >= 0 ? (const UObject*)(Cast<UMaterialInstanceDynamic>(M) ? Cast<UMaterialInstanceDynamic>(M)->Parent.Get() : M) : nullptr),
					C->Bounds.SphereRadius, *(C->Bounds.Origin - P).ToCompactString());
			}
		}
	}

	void Tick(float RaceSeconds)
	{
		struct FVariant { const TCHAR* Label; const TCHAR* CVar; float On, Off; TArray<float> Diff, OnMs, OffMs; };
		static FVariant V[] = {
			{ TEXT("ground decal (8 cars)"), TEXT("apex.Car.GroundDecal"), 1.f, 0.f },
			{ TEXT("night reflections"), TEXT("apex.Car.NightReflections"), 1.f, 0.f },
			{ TEXT("nitro on all cars"), TEXT("apex.Car.ForceNitro"), 1.f, 0.f } };
		static int32 Frame = 0, Var = 0, Printed = 0;
		static TArray<float> Phase[3];   // on, off, on: the two "on" phases bracket the "off" one, so a drift cancels
		if (RaceSeconds < 12.f) { return; }
		constexpr int32 PhaseFrames = 9, Settle = 5;   // the GPU number lags the game thread by a few frames
		const int32 P = Frame / PhaseFrames;
		FVariant& X = V[Var];
		if (Frame % PhaseFrames == 0)
		{
			if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(X.CVar)) { C->Set(P == 1 ? X.Off : X.On, ECVF_SetByConsole); }
		}
		if (Frame % PhaseFrames >= Settle) { Phase[P].Add((float)FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())); }
		if (++Frame < 3 * PhaseFrames) { return; }
		Frame = 0;
		auto Min = [](const TArray<float>& A) { return A.Num() ? FMath::Min(A) : 0.f; };   // contention only ever adds time
		const float On = 0.5f * (Min(Phase[0]) + Min(Phase[2])), Off = Min(Phase[1]);
		for (TArray<float>& A : Phase) { A.Reset(); }
		X.Diff.Add(On - Off);
		X.OnMs.Add(On);
		X.OffMs.Add(Off);
		// Leave the shipping state: decal and reflections on, no forced nitro.
		if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(X.CVar)) { C->Set(Var == 2 ? 0.f : 1.f, ECVF_SetByConsole); }
		Var = (Var + 1) % (int32)UE_ARRAY_COUNT(V);
		if (Var == 0 && (++Printed % 8) == 0)
		{
			auto Q = [](TArray<float> A, float K) { A.Sort(); return A.Num() ? A[FMath::Clamp((int32)(K * A.Num()), 0, A.Num() - 1)] : 0.f; };
			for (const FVariant& Y : V)
			{
				UE_LOG(LogApex, Log, TEXT("ApexCarAB: %-24s n %3d | GPU cost median %+.2f ms (quartiles %+.2f .. %+.2f) | best 10%%: on %.2f off %.2f ms"),
					Y.Label, Y.Diff.Num(), Q(Y.Diff, 0.5f), Q(Y.Diff, 0.25f), Q(Y.Diff, 0.75f), Q(Y.OnMs, 0.1f), Q(Y.OffMs, 0.1f));
			}
		}
	}
}
