#include "ApexTrafficCar.h"
#include "ApexAssetRegistry.h"
#include "ApexTrafficManager.h"
#include "ApexTrack.h"
#include "ApexVehicle.h"
#include "ApexWheelMotion.h"
#include "ApexSfx.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"

#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Dom/JsonObject.h"
#include "Engine/CollisionProfile.h"
#include "Engine/HitResult.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	const FVector ParkLocation(0.f, 0.f, -60000.f);
	constexpr float TailGlowOn = 40.f;
	constexpr float HeadGlowOn = 14.f;
	constexpr float LaneChangeRate = 170.f; // cm/s sideways

	void SetBox(UStaticMeshComponent* C, const FVector& Center, const FVector& SizeCm)
	{
		if (C)
		{
			C->SetRelativeLocation(Center);
			C->SetRelativeRotation(FRotator::ZeroRotator);
			C->SetRelativeScale3D(SizeCm / 100.f); // BasicShapes cube is 100 cm, pivot at centre
			C->SetVisibility(true);
		}
	}

	void SetWheel(UStaticMeshComponent* C, const FVector& Center, float Radius, float Width)
	{
		if (C)
		{
			C->SetRelativeLocation(Center);
			C->SetRelativeRotation(FRotator(0.f, 0.f, 90.f)); // cylinder axis Z -> Y (axle)
			C->SetRelativeScale3D(FVector(Radius * 2.f / 100.f, Radius * 2.f / 100.f, Width / 100.f));
			C->SetVisibility(true);
		}
	}
}

AApexTrafficCar::AApexTrafficCar()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics; // set the kinematic target before the physics step

	Body = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
	RootComponent = Body;
	Body->SetBoxExtent(HalfExtent);
	Body->SetMobility(EComponentMobility::Movable);
	RestoreCollision();
	Body->SetSimulatePhysics(false);
	Body->SetNotifyRigidBodyCollision(true);  // UE-API-CHECK: kinematic body receives OnComponentHit from simulated vehicles
	Body->SetGenerateOverlapEvents(false);
	Body->SetCanEverAffectNavigation(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	UStaticMesh* Cube = CubeFinder.Succeeded() ? CubeFinder.Object : nullptr;
	UStaticMesh* Cylinder = CylinderFinder.Succeeded() ? CylinderFinder.Object : nullptr;

	Chassis = MakePart(TEXT("Chassis"), Cube);
	Cabin = MakePart(TEXT("Cabin"), Cube);
	Glass = MakePart(TEXT("Glass"), Cube);
	Cargo = MakePart(TEXT("Cargo"), Cube);
	static const TCHAR* WheelNames[4] = { TEXT("WheelFL"), TEXT("WheelFR"), TEXT("WheelRL"), TEXT("WheelRR") };
	for (int32 i = 0; i < 4; ++i)
	{
		Wheels.Add(MakePart(WheelNames[i], Cylinder));
	}
	TailLightL = MakePart(TEXT("TailLightL"), Cube);
	TailLightR = MakePart(TEXT("TailLightR"), Cube);
	HeadLightL = MakePart(TEXT("HeadLightL"), Cube);
	HeadLightR = MakePart(TEXT("HeadLightR"), Cube);
	TailLightL->SetCastShadow(false);
	TailLightR->SetCastShadow(false);
	HeadLightL->SetCastShadow(false);
	HeadLightR->SetCastShadow(false);
	WheelMotion = CreateDefaultSubobject<UApexWheelMotionComponent>(TEXT("WheelMotion"));

	ApplyLayout();
}

UStaticMeshComponent* AApexTrafficCar::MakePart(const TCHAR* Name, UStaticMesh* Mesh)
{
	UStaticMeshComponent* C = CreateDefaultSubobject<UStaticMeshComponent>(Name);
	C->SetupAttachment(Body);
	if (Mesh)
	{
		C->SetStaticMesh(Mesh);
	}
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->bReceivesDecals = false;   // the car's own ground decal must not climb its sills
	return C;
}

void AApexTrafficCar::BeginPlay()
{
	Super::BeginPlay();
	EnsureMaterials();
	Body->OnComponentHit.AddDynamic(this, &AApexTrafficCar::OnBodyHit);

	if (!Track)
	{
		Track = AApexTrack::Get(this);
	}
	bNight = !Track || Track->GetTheme().bNight;
	// A lone car placed by hand (no manager): start cruising from where it stands.
	if (!Manager.IsValid() && !bActive && Track && Track->GetLapLength() > 0.f)
	{
		const FVector Loc = GetActorLocation();
		PlaceOnTrack(Track->GetDistanceAlongTrack(Loc), Track->GetLateralOffset(Loc), FMath::FRandRange(90.f, 130.f));
	}
}

void AApexTrafficCar::InitTraffic(AApexTrafficManager* InManager, AApexTrack* InTrack)
{
	Manager = InManager;
	Track = InTrack;
}

void AApexTrafficCar::EnsureMaterials()
{
	if (PaintMID)
	{
		return;
	}
	PaintMID = ApexAssets::MakePaint(this, FLinearColor(0.55f, 0.56f, 0.58f), 0.35f, 0.4f);
	CargoMID = ApexAssets::MakePaint(this, FLinearColor(0.8f, 0.8f, 0.78f), 0.1f, 0.6f);
	GlassMID = ApexAssets::MakePaint(this, FLinearColor(0.01f, 0.012f, 0.02f), 0.6f, 0.06f);
	TyreMID = ApexAssets::MakePaint(this, FLinearColor(0.015f, 0.015f, 0.015f), 0.f, 0.85f);
	TailMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.02f, 0.02f), TailGlowOn);
	HeadMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.9f, 0.75f), HeadGlowOn);

	if (Chassis) Chassis->SetMaterial(0, PaintMID);
	if (Glass) Glass->SetMaterial(0, GlassMID);
	if (Cargo) Cargo->SetMaterial(0, CargoMID);
	for (UStaticMeshComponent* W : Wheels)
	{
		if (W) W->SetMaterial(0, TyreMID);
	}
	if (TailLightL) TailLightL->SetMaterial(0, TailMID);
	if (TailLightR) TailLightR->SetMaterial(0, TailMID);
	if (HeadLightL) HeadLightL->SetMaterial(0, HeadMID);
	if (HeadLightR) HeadLightR->SetMaterial(0, HeadMID);
	ApplyLayout(); // sets the Cabin material per variant
}

void AApexTrafficCar::Configure(EApexTrafficVariant InVariant, const FLinearColor& Paint)
{
	EnsureMaterials();
	Variant = InVariant;
	if (PaintMID)
	{
		PaintMID->SetVectorParameterValue(ApexConst::ParamColor, Paint);
	}
	if (CargoMID)
	{
		// Box trucks wear a pale livery; tint it faintly with the cab colour.
		const FLinearColor Pale = FLinearColor::LerpUsingHSV(FLinearColor(0.82f, 0.82f, 0.8f), Paint, 0.15f);
		CargoMID->SetVectorParameterValue(ApexConst::ParamColor, Pale);
	}
	ApplyLayout();
	ApplyImportedLook(Paint);

	FApexCarFootprint Foot;
	Foot.HalfLength = HalfExtent.X - 4.f;
	Foot.HalfWidth = HalfExtent.Y - 2.f;
	if (bImported)
	{
		Foot.FrontAxleX = ImportHubs[0].X;
		Foot.RearAxleX = ImportHubs[2].X;
		Foot.FrontTrackY = FMath::Abs(ImportHubs[0].Y);
		Foot.RearTrackY = FMath::Abs(ImportHubs[2].Y);
		Foot.TyreHalfWidth = Variant == EApexTrafficVariant::Truck ? 15.f : 11.f;
	}
	else if (Wheels.Num() == 4 && Wheels[0] && Wheels[2])
	{
		Foot.FrontAxleX = Wheels[0]->GetRelativeLocation().X;
		Foot.RearAxleX = Wheels[2]->GetRelativeLocation().X;
		Foot.FrontTrackY = Foot.RearTrackY = FMath::Abs(Wheels[0]->GetRelativeLocation().Y);
		Foot.TyreHalfWidth = 12.f;
	}
	GroundDecal.Create(this, Foot, false);
}

void AApexTrafficCar::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GroundDecal.Destroy();
	Super::EndPlay(EndPlayReason);
}

bool AApexTrafficCar::ApplyImportedLook(const FLinearColor& Paint)
{
	static const FName Group(TEXT("environment_props"));
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	FName Name;
	switch (Variant)
	{
	case EApexTrafficVariant::Van:   Name = TEXT("SM_Traffic_Van"); break;
	case EApexTrafficVariant::Truck: Name = TEXT("SM_Traffic_BoxTruck"); break;
	default:
	{
		// Mostly private cars, now and then a taxi.
		const float R = FMath::FRand();
		Name = R < 0.45f ? TEXT("SM_Traffic_Sedan") : (R < 0.82f ? TEXT("SM_Traffic_Hatchback") : TEXT("SM_Traffic_Taxi"));
		break;
	}
	}
	FApexTrafficVehicleInfo Info;
	bImported = Registry && Registry->GetTrafficInfo(Name, Info) && Info.Body && Info.Wheel;
	auto ShowBoxes = [this](bool bShow)
	{
		for (UStaticMeshComponent* C : { Chassis.Get(), Cabin.Get(), Glass.Get(), TailLightL.Get(), TailLightR.Get(), HeadLightL.Get(), HeadLightR.Get() })
		{
			if (C) { C->SetVisibility(bShow); }
		}
		for (UStaticMeshComponent* C : Wheels) { if (C) { C->SetVisibility(bShow); } }
		if (Cargo && !bShow) { Cargo->SetVisibility(false); }
	};
	if (!bImported)
	{
		if (ImportBody) { ImportBody->SetVisibility(false); }
		for (UStaticMeshComponent* C : ImportWheels) { if (C) { C->SetVisibility(false); } }
		WheelMotion->ClearWheels(); // or the last body's spinning rims would stay behind
		return false;
	}
	ShowBoxes(false);
	ImportName = Name;
	ImportMesh = Info.Body;
	ImportWreckMesh = Info.Wrecked;
	ImportWheelRadius = Info.WheelRadius;
	for (int32 i = 0; i < 4; ++i)
	{
		ImportHubs[i] = WreckHubs[i] = Info.WheelHubs[i];
	}
	// Wrecked bodies have pushed-back front hubs (traffic.json vehicles.<name>.wrecked.wheel_hubs_cm).
	if (const TSharedPtr<FJsonObject> Doc = Registry->GetDataFile(TEXT("traffic.json")))
	{
		const TSharedPtr<FJsonObject>* Vehicles = nullptr;
		const TSharedPtr<FJsonObject>* V = nullptr;
		const TSharedPtr<FJsonObject>* W = nullptr;
		const TSharedPtr<FJsonObject>* Hubs = nullptr;
		if (Doc->TryGetObjectField(TEXT("vehicles"), Vehicles) && (*Vehicles)->TryGetObjectField(Name.ToString(), V)
			&& (*V)->TryGetObjectField(TEXT("wrecked"), W) && (*W)->TryGetObjectField(TEXT("wheel_hubs_cm"), Hubs))
		{
			const TCHAR* Keys[4] = { TEXT("FL"), TEXT("FR"), TEXT("RL"), TEXT("RR") };
			for (int32 i = 0; i < 4; ++i)
			{
				const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
				if ((*Hubs)->TryGetArrayField(Keys[i], A) && A->Num() == 3)
				{
					WreckHubs[i] = FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
				}
			}
		}
	}

	auto NewPart = [this](const TCHAR* PartName)
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), PartName));
		C->SetMobility(EComponentMobility::Movable);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->bReceivesDecals = false;
		C->SetupAttachment(Body);
		C->RegisterComponent();
		return C;
	};
	if (!ImportBody) { ImportBody = NewPart(TEXT("TrafficBody")); }
	while (ImportWheels.Num() < 4) { ImportWheels.Add(NewPart(TEXT("TrafficWheel"))); }

	const FBox B = ImportMesh->GetBoundingBox();
	HalfExtent = FVector(0.485f * B.GetSize().X, FMath::Min(0.47f * B.GetSize().Y, HalfExtent.Y + 8.f), 0.5f * B.Max.Z);
	Body->SetBoxExtent(HalfExtent, false);

	for (UStaticMeshComponent* C : ImportWheels)
	{
		C->SetStaticMesh(Info.Wheel);
		C->EmptyOverrideMaterials();
		Registry->ApplySlotMaterials(C, Group);
		C->SetVisibility(true);
	}
	ImportBody->SetVisibility(true);
	if (PaintMID)
	{
		PaintMID->SetVectorParameterValue(ApexConst::ParamColor, Name == TEXT("SM_Traffic_Taxi") && Info.Paints.Num() > 0 ? Info.Paints[0] : Paint);
	}
	WheelMotion->ClearWheels();
	for (int32 i = 0; i < 4; ++i)
	{
		FApexWheelSetup Setup;
		Setup.Modelled = ImportWheels[i];
		Setup.StillParent = Body;
		Setup.Radius = ImportWheelRadius;
		Setup.SpinSign = ImportHubs[i].Y > 0.f ? -1.f : 1.f;
		Setup.bLiteral = true;
		WheelMotion->AddWheel(Setup);
	}
	SetImportedWrecked(false);
	return true;
}

void AApexTrafficCar::SetImportedWrecked(bool bWrecked)
{
	if (!bImported || !ImportBody)
	{
		return;
	}
	UStaticMesh* Mesh = bWrecked && ImportWreckMesh ? ImportWreckMesh.Get() : ImportMesh.Get();
	if (ImportBody->GetStaticMesh() != Mesh)
	{
		ImportBody->SetStaticMesh(Mesh);
	}
	ImportBody->EmptyOverrideMaterials();
	UApexAssetRegistry::Get(this)->ApplySlotMaterials(ImportBody, FName(TEXT("environment_props")));
	const int32 PaintSlot = ImportBody->GetMaterialIndex(FName(TEXT("M_Paint")));
	if (PaintSlot != INDEX_NONE && PaintMID)
	{
		ImportBody->SetMaterial(PaintSlot, PaintMID);
	}
	ImportBody->SetRelativeLocation(FVector(0.f, 0.f, -HalfExtent.Z));   // mesh pivot is on the ground
	const FVector* Hubs = bWrecked && ImportWreckMesh ? WreckHubs : ImportHubs;
	for (int32 i = 0; i < 4 && i < ImportWheels.Num(); ++i)
	{
		const bool bRight = Hubs[i].Y > 0.f;
		const FRotator Bent = bWrecked && i < 2 ? FRotator(0.f, bRight ? -12.f : 12.f, bRight ? -8.f : 8.f) : FRotator::ZeroRotator;
		WheelHubRot[i] = (FRotator(0.f, bRight ? 180.f : 0.f, 0.f) + Bent).Quaternion();
		const FVector Hub = Hubs[i] - FVector(0.f, 0.f, HalfExtent.Z);
		ImportWheels[i]->SetRelativeLocationAndRotation(Hub, WheelHubRot[i]);
		WheelMotion->SetStillTransform(i, FTransform(WheelHubRot[i], Hub));
	}
}

void AApexTrafficCar::PlaceWheels(float Dt)
{
	if (!bImported)
	{
		return;
	}
	// True speed over the wheel's own radius; the spinning-rim art takes over from the modelled spokes (ApexWheelMotion).
	FApexWheelDrive D;
	D.Dt = Dt;
	D.TimeDilation = FMath::Max(GetActorTimeDilation(), 0.01f);
	D.bPowered = !bSmashed;
	D.bWrecked = bSmashed;   // tumbling: the wheels spin on and wind down
	FApexWheelContact C[4];
	for (FApexWheelContact& W : C)
	{
		W.bGrounded = !bSmashed;
		W.GroundSpeed = CurrentSpeed;
	}
	WheelMotion->Update(D, C, 4);
	for (int32 i = 0; i < 4 && i < ImportWheels.Num(); ++i)
	{
		// One left-hand wheel mesh, turned round for the right side: its spin runs the other way there.
		const float Turn = WheelMotion->GetAngleDeg(i);
		ImportWheels[i]->SetRelativeRotation(WheelHubRot[i] * FRotator(ImportHubs[i].Y > 0.f ? Turn : -Turn, 0.f, 0.f).Quaternion());
	}
}

void AApexTrafficCar::UpdateGround()
{
	if (!GroundDecal.IsValidDecal())
	{
		return;
	}
	FApexCarGroundState S;
	const FTransform T = GetActorTransform();
	S.Forward = T.GetUnitAxis(EAxis::X);
	S.bVisible = bActive;
	if (!bSmashed)
	{
		S.GroundNormal = T.GetUnitAxis(EAxis::Z);
		S.GroundPoint = T.GetLocation() - S.GroundNormal * HalfExtent.Z;
		S.TailStrength = bNight ? 0.3f : 0.f;
	}
	else
	{
		// Tumbling: a soft blob on the road that tightens as the wreck comes down.
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexTrafficGround), false, this);
		const FVector Start = T.GetLocation() + FVector(0.f, 0.f, 20.f);
		if (GetWorld()->LineTraceSingleByChannel(Hit, Start, Start - FVector(0.f, 0.f, 1200.f), ECC_Visibility, Q) && Hit.ImpactNormal.Z > 0.5f)
		{
			S.GroundPoint = Hit.ImpactPoint;
			S.GroundNormal = Hit.ImpactNormal;
			S.HeightCm = FMath::Max(8.f, (float)Hit.Distance - HalfExtent.Z - 20.f);
			S.TyreContact = FVector4f(0.f, 0.f, 0.f, 0.f);
		}
		else
		{
			S.bVisible = false;
		}
	}
	GroundDecal.Update(S);

	if (ApexGroundLog::IsOn() && bActive && !bSmashed)
	{
		ApexGroundLog::FCarSample C;
		C.Car = this;
		// Within 160 m of the camera the wheels are traced on to the real surface; beyond it the car follows the road line.
		const APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
		C.Kind = PCM && FVector::DistSquared(PCM->GetCameraLocation(), T.GetLocation()) < FMath::Square(15500.f) ? TEXT("traffic") : TEXT("traffic>160m");
		C.SpeedKmh = CurrentSpeed * ApexConst::CmsToKmh;
		C.bGrounded = true;
		for (int32 i = 0; i < 4; ++i)
		{
			if (bImported) { ApexGroundLog::SampleWheel(C, i, ImportWheels[i], true, false); }
			else if (Wheels.IsValidIndex(i)) { ApexGroundLog::SampleWheel(C, i, Wheels[i], true, true); }
		}
	}
}

void AApexTrafficCar::ApplyLayout()
{
	UStaticMeshComponent* WFL = Wheels.IsValidIndex(0) ? Wheels[0].Get() : nullptr;
	UStaticMeshComponent* WFR = Wheels.IsValidIndex(1) ? Wheels[1].Get() : nullptr;
	UStaticMeshComponent* WRL = Wheels.IsValidIndex(2) ? Wheels[2].Get() : nullptr;
	UStaticMeshComponent* WRR = Wheels.IsValidIndex(3) ? Wheels[3].Get() : nullptr;

	switch (Variant)
	{
	case EApexTrafficVariant::Sedan:
	{
		HalfExtent = FVector(225.f, 93.f, 72.f);
		MassKg = 1300.f;
		SmashClosingKmh = 28.f;
		const float Z0 = -HalfExtent.Z;
		SetBox(Chassis, FVector(0.f, 0.f, Z0 + 48.f), FVector(450.f, 186.f, 60.f));
		SetBox(Cabin, FVector(-25.f, 0.f, Z0 + 104.f), FVector(235.f, 168.f, 52.f));
		SetBox(Glass, FVector(-25.f, 0.f, Z0 + 102.f), FVector(241.f, 172.f, 38.f));
		if (Cargo) Cargo->SetVisibility(false);
		const float WR = 33.f, WW = 24.f, WX = 145.f, WY = 81.f, WZ = Z0 + WR;
		SetWheel(WFL, FVector(WX, -WY, WZ), WR, WW);
		SetWheel(WFR, FVector(WX, WY, WZ), WR, WW);
		SetWheel(WRL, FVector(-WX, -WY, WZ), WR, WW);
		SetWheel(WRR, FVector(-WX, WY, WZ), WR, WW);
		SetBox(TailLightL, FVector(-226.f, -62.f, Z0 + 62.f), FVector(4.f, 40.f, 12.f));
		SetBox(TailLightR, FVector(-226.f, 62.f, Z0 + 62.f), FVector(4.f, 40.f, 12.f));
		SetBox(HeadLightL, FVector(226.f, -62.f, Z0 + 58.f), FVector(4.f, 36.f, 12.f));
		SetBox(HeadLightR, FVector(226.f, 62.f, Z0 + 58.f), FVector(4.f, 36.f, 12.f));
		if (Cabin && PaintMID) Cabin->SetMaterial(0, PaintMID);
		break;
	}
	case EApexTrafficVariant::Van:
	{
		HalfExtent = FVector(250.f, 100.f, 105.f);
		MassKg = 2200.f;
		SmashClosingKmh = 34.f;
		const float Z0 = -HalfExtent.Z;
		SetBox(Chassis, FVector(-35.f, 0.f, Z0 + 102.f), FVector(430.f, 200.f, 165.f));
		SetBox(Cabin, FVector(215.f, 0.f, Z0 + 68.f), FVector(70.f, 196.f, 95.f));   // nose
		SetBox(Glass, FVector(40.f, 0.f, Z0 + 147.f), FVector(330.f, 204.f, 46.f));  // windscreen + side windows
		if (Cargo) Cargo->SetVisibility(false);
		const float WR = 36.f, WW = 26.f, WX = 170.f, WY = 87.f, WZ = Z0 + WR;
		SetWheel(WFL, FVector(WX, -WY, WZ), WR, WW);
		SetWheel(WFR, FVector(WX, WY, WZ), WR, WW);
		SetWheel(WRL, FVector(-WX, -WY, WZ), WR, WW);
		SetWheel(WRR, FVector(-WX, WY, WZ), WR, WW);
		SetBox(TailLightL, FVector(-251.f, -78.f, Z0 + 95.f), FVector(4.f, 22.f, 40.f));
		SetBox(TailLightR, FVector(-251.f, 78.f, Z0 + 95.f), FVector(4.f, 22.f, 40.f));
		SetBox(HeadLightL, FVector(251.f, -70.f, Z0 + 60.f), FVector(4.f, 36.f, 14.f));
		SetBox(HeadLightR, FVector(251.f, 70.f, Z0 + 60.f), FVector(4.f, 36.f, 14.f));
		if (Cabin && PaintMID) Cabin->SetMaterial(0, PaintMID);
		break;
	}
	case EApexTrafficVariant::Truck:
	{
		HalfExtent = FVector(380.f, 122.f, 160.f);
		MassKg = 6000.f;
		SmashClosingKmh = 50.f;
		const float Z0 = -HalfExtent.Z;
		SetBox(Chassis, FVector(270.f, 0.f, Z0 + 128.f), FVector(220.f, 236.f, 200.f)); // cab
		SetBox(Cabin, FVector(-60.f, 0.f, Z0 + 43.f), FVector(640.f, 180.f, 30.f));     // frame rail
		SetBox(Glass, FVector(345.f, 0.f, Z0 + 180.f), FVector(42.f, 226.f, 70.f));     // windscreen
		SetBox(Cargo, FVector(-105.f, 0.f, Z0 + 180.f), FVector(530.f, 244.f, 280.f));  // box
		const float WR = 48.f, WW = 34.f, WY = 105.f, WZ = Z0 + WR;
		SetWheel(WFL, FVector(290.f, -WY, WZ), WR, WW);
		SetWheel(WFR, FVector(290.f, WY, WZ), WR, WW);
		SetWheel(WRL, FVector(-230.f, -WY, WZ), WR, WW);
		SetWheel(WRR, FVector(-230.f, WY, WZ), WR, WW);
		SetBox(TailLightL, FVector(-371.f, -95.f, Z0 + 60.f), FVector(4.f, 30.f, 18.f));
		SetBox(TailLightR, FVector(-371.f, 95.f, Z0 + 60.f), FVector(4.f, 30.f, 18.f));
		SetBox(HeadLightL, FVector(381.f, -85.f, Z0 + 70.f), FVector(4.f, 40.f, 18.f));
		SetBox(HeadLightR, FVector(381.f, 85.f, Z0 + 70.f), FVector(4.f, 40.f, 18.f));
		if (Cabin && TyreMID) Cabin->SetMaterial(0, TyreMID);
		break;
	}
	}

	if (Body)
	{
		Body->SetBoxExtent(HalfExtent, false);
	}
}

void AApexTrafficCar::SetLightsOn(bool bOn)
{
	if (TailMID)
	{
		TailMID->SetScalarParameterValue(ApexConst::ParamEmissive, bOn ? TailGlowOn : 1.5f);
	}
	if (HeadMID)
	{
		HeadMID->SetScalarParameterValue(ApexConst::ParamEmissive, bOn ? HeadGlowOn : 0.3f);
	}
}

void AApexTrafficCar::RestoreCollision()
{
	// Block everything, but as object type Vehicle (racers are PhysicsBody via the "ApexVehicle" profile):
	// a ghosted racer ignores ECC_Vehicle and so passes through traffic, and wheel traces (Visibility) can land on roofs.
	Body->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
	Body->SetCollisionObjectType(ECC_Vehicle);
	Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore); // never pull the chase cam in
}

FTransform AApexTrafficCar::ComputeTrackTransform() const
{
	FTransform T = Track->GetTransformAtDistance(Distance, Lateral);
	T.SetScale3D(FVector::OneVector);
	// Stand on the road under the four tyres (crown, bank and grade), not on the centre line: a flat car at the centre
	// sample floated up to 3 cm and its corners cut into crests.
	float WX = 145.f, WY = 80.f;
	if (bImported)
	{
		WX = ImportHubs[0].X;
		WY = FMath::Abs(ImportHubs[0].Y);
	}
	else if (Wheels.Num() == 4 && Wheels[0])
	{
		WX = FMath::Abs(Wheels[0]->GetRelativeLocation().X);
		WY = FMath::Abs(Wheels[0]->GetRelativeLocation().Y);
	}
	FVector FL = Track->GetTransformAtDistance(Distance + WX, Lateral - WY).GetLocation();
	FVector FR = Track->GetTransformAtDistance(Distance + WX, Lateral + WY).GetLocation();
	FVector RL = Track->GetTransformAtDistance(Distance - WX, Lateral - WY).GetLocation();
	FVector RR = Track->GetTransformAtDistance(Distance - WX, Lateral + WY).GetLocation();
	// Near the camera, stand on what is really there: set-piece decks sit a few cm above the road line.
	const APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
	if (PCM && FVector::DistSquared(PCM->GetCameraLocation(), FL) < FMath::Square(16000.f))
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexTrafficWheel), false, this);
		for (FVector* P : { &FL, &FR, &RL, &RR })
		{
			FHitResult Hit;
			if (GetWorld()->LineTraceSingleByChannel(Hit, *P + FVector(0.f, 0.f, 60.f), *P - FVector(0.f, 0.f, 60.f), ECC_Visibility, Q)
				&& !Hit.bStartPenetrating && Hit.ImpactNormal.Z > 0.7f && !(Hit.GetActor() && (Hit.GetActor()->IsA<AApexVehicle>() || Hit.GetActor()->IsA<AApexTrafficCar>())))
			{
				*P = Hit.ImpactPoint;
			}
		}
	}
	const FVector Fwd = (FL + FR - RL - RR).GetSafeNormal();
	const FVector Right = (FR + RR - FL - RL).GetSafeNormal();
	const FVector Up = FVector::CrossProduct(Fwd, Right).GetSafeNormal();
	if (!Fwd.IsNearlyZero() && Up.Z > 0.3f)
	{
		T.SetRotation(FRotationMatrix::MakeFromXZ(Fwd, Up).ToQuat());
		T.SetLocation(0.25f * (FL + FR + RL + RR) + Up * (HalfExtent.Z - 0.3f));
	}
	else
	{
		T.SetLocation(T.GetLocation() + T.GetRotation().GetUpVector() * HalfExtent.Z);
	}
	return T;
}

void AApexTrafficCar::PlaceOnTrack(float InDistance, float LaneOffset, float CruiseKmh)
{
	if (!Track)
	{
		return;
	}
	EnsureMaterials();

	Distance = InDistance;
	Lateral = TargetLane = LaneOffset;
	CruiseSpeed = CurrentSpeed = FMath::Max(CruiseKmh, 20.f) * ApexConst::KmhToCms;
	SpeedLimit = 1.e6f;
	ShoveTimer = ShoveLateral = 0.f;
	bSmashed = false;
	SetImportedWrecked(false);
	WheelMotion->Snap();
	bWantsRecycle = false;
	DespawnTimer = 0.f;
	JumpCheckTimer = FMath::FRandRange(0.f, 0.25f);

	if (Body->IsSimulatingPhysics())
	{
		Body->SetSimulatePhysics(false);
	}
	RestoreCollision();
	SetActorHiddenInGame(false);
	SetActorEnableCollision(true);
	SetLightsOn(true);

	const FTransform T = ComputeTrackTransform();
	SetActorTransform(T, false, nullptr, ETeleportType::TeleportPhysics);
	LastLocation = T.GetLocation();
	bHasLastLocation = true;
	KinematicVelocity = T.GetRotation().GetForwardVector() * CurrentSpeed;

	bActive = true;
	bEverPlaced = true;
	SetActorTickEnabled(true);
}

void AApexTrafficCar::Deactivate()
{
	bActive = false;
	bSmashed = false;
	bWantsRecycle = false;
	KinematicVelocity = FVector::ZeroVector;
	bHasLastLocation = false;
	if (Body && Body->IsSimulatingPhysics())
	{
		Body->SetSimulatePhysics(false);
	}
	SetActorHiddenInGame(true);
	SetActorEnableCollision(false);
	SetActorLocationAndRotation(ParkLocation, FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
	UpdateGround();
	SetActorTickEnabled(false);
}

FVector AApexTrafficCar::GetVelocity() const
{
	if (!bActive)
	{
		return FVector::ZeroVector;
	}
	if (bSmashed)
	{
		return (Body && Body->IsSimulatingPhysics()) ? Body->GetPhysicsLinearVelocity() : KinematicVelocity;
	}
	return KinematicVelocity;
}

void AApexTrafficCar::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bActive)
	{
		return;
	}

	if (bSmashed)
	{
		PlaceWheels(DeltaSeconds);
		UpdateGround();
		DespawnTimer -= DeltaSeconds;
		if (DespawnTimer <= 0.f)
		{
			if (AApexTrafficManager* M = Manager.Get())
			{
				M->ReleaseCar(this);
			}
			else
			{
				Destroy();
			}
		}
		return;
	}

	const float Dt = FMath::Min(DeltaSeconds, 0.05f);
	if (!Track || Dt <= 0.f)
	{
		return;
	}
	const float L = Track->GetLapLength();
	if (L <= 0.f)
	{
		return;
	}

	// Cruise along the lane; the manager lowers SpeedLimit when boxed in behind slower traffic.
	if (ShoveTimer > 0.f)
	{
		ShoveTimer -= Dt;
		CurrentSpeed = ShoveSpeed;
	}
	else
	{
		CurrentSpeed = FMath::FInterpTo(CurrentSpeed, FMath::Min(CruiseSpeed, SpeedLimit), Dt, 1.2f);
	}
	Distance = FMath::Fmod(Distance + CurrentSpeed * Dt, L);
	if (Distance < 0.f)
	{
		Distance += L;
	}
	const float PrevLateral = Lateral;
	if (FMath::Abs(ShoveLateral) > 5.f)
	{
		// Slides aside, then the driver steers back to the lane (the pull back starts when the shove has died down).
		const float Limit = FMath::Max(Track->GetWidthAtDistance(Distance) * 0.5f - HalfExtent.Y - 20.f, 0.f);
		Lateral = FMath::Clamp(Lateral + ShoveLateral * Dt, -Limit, Limit);
		ShoveLateral *= FMath::Exp(-4.f * Dt);
	}
	else
	{
		Lateral = FMath::FInterpConstantTo(Lateral, TargetLane, Dt, LaneChangeRate);
	}

	FTransform T = ComputeTrackTransform();
	const float LateralVel = (Lateral - PrevLateral) / Dt;
	if (!FMath::IsNearlyZero(LateralVel))
	{
		// Nose into the lane change a touch.
		const float Yaw = FMath::Atan2(LateralVel, FMath::Max(CurrentSpeed, 100.f));
		T.ConcatenateRotation(FQuat(FVector::UpVector, Yaw));
	}

	const FVector NewLoc = T.GetLocation();
	if (bHasLastLocation)
	{
		KinematicVelocity = (NewLoc - LastLocation) / Dt;
		// Guard against lap-wrap or spline glitches producing absurd velocities.
		if (KinematicVelocity.SizeSquared() > FMath::Square(CurrentSpeed * 2.f + 1000.f))
		{
			KinematicVelocity = T.GetRotation().GetForwardVector() * CurrentSpeed;
		}
	}
	LastLocation = NewLoc;
	bHasLastLocation = true;
	// ETeleportType::None so Chaos treats this as a kinematic target with velocity: contacts push cars realistically.
	SetActorLocationAndRotation(NewLoc, T.GetRotation(), false, nullptr, ETeleportType::None);
	PlaceWheels(Dt);
	UpdateGround();

	// Jumps: far from the player the manager recycles us (bWantsRecycle); near the player we launch off the ramp for real.
	if (bWantsRecycle)
	{
		if (Track->IsJumpAhead(Distance, 450.f))
		{
			bSmashed = true; // out of play: no longer a near-miss/takedown target
			DespawnTimer = DespawnDelay;
			// Same collision as a smashed car: world + other traffic only, never racers.
			Body->SetCollisionResponseToAllChannels(ECR_Ignore);
			Body->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
			Body->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
			Body->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block);
			Body->SetSimulatePhysics(true);
			Body->SetMassOverrideInKg(NAME_None, MassKg, true);
			Body->SetPhysicsLinearVelocity(KinematicVelocity + T.GetRotation().GetUpVector() * 150.f);
		}
	}
	else
	{
		JumpCheckTimer -= Dt;
		if (JumpCheckTimer <= 0.f)
		{
			JumpCheckTimer = 0.25f;
			bWantsRecycle = Track->IsJumpAhead(Distance, 2500.f);
		}
	}
}

void AApexTrafficCar::OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (!bActive || bSmashed)
	{
		return;
	}
	AApexVehicle* V = Cast<AApexVehicle>(OtherActor);
	if (!V || V->IsGhosted())
	{
		return;
	}
	const FVector RelVel = V->GetVelocity() - KinematicVelocity;
	FVector Dir = GetActorLocation() - V->GetActorLocation();
	Dir.Z = 0.f;
	Dir = Dir.GetSafeNormal();
	const float ClosingKmh = FVector::DotProduct(RelVel, Dir) * ApexConst::CmsToKmh;
	// Mirror the vehicle's takedown gate (racing speed + enough closing speed) so nearly every smash is also
	// a credited Takedown; slow bumps just bounce off the kinematic body.
	// (No impulse test: a slow racer against this kinematic body reports impulses of any size. AApexVehicle::ShoveOff has it.)
	const bool bFastEnough = V->GetSpeedKmh() >= 75.f && ClosingKmh >= SmashClosingKmh;
	if (bFastEnough)
	{
		Smash(V, RelVel * 0.8f + Dir * 600.f);
	}
}

void AApexTrafficCar::Shove(const AApexVehicle* By, const FVector& Push, float Dv)
{
	if (!bActive || bSmashed || !By)
	{
		return;
	}
	const FVector Fwd = GetActorForwardVector();
	const FVector Right = GetActorRightVector();
	const float Along = (float)FVector::DotProduct(Push, Fwd);
	const float Across = (float)FVector::DotProduct(Push, Right);
	const float Theirs = (float)FVector::DotProduct(By->GetVelocity(), Fwd);
	// Pushed from behind: roll a little faster than the racer. Ran into one: brake to a little below its speed. Then the two
	// part, and nothing keeps pressing.
	ShoveSpeed = CurrentSpeed;
	if (Along > 0.35f) { ShoveSpeed = FMath::Max(CurrentSpeed, Theirs + 90.f); }
	else if (Along < -0.35f) { ShoveSpeed = FMath::Clamp(Theirs - 120.f, 0.f, CurrentSpeed); }
	CurrentSpeed = ShoveSpeed;
	ShoveLateral = FMath::Clamp(Across * FMath::Max(FMath::Abs(Dv), 160.f), -320.f, 320.f);
	ShoveTimer = 0.7f;
}

void AApexTrafficCar::Wreck(AActor* InstigatorActor)
{
	Smash(InstigatorActor, FVector::ZeroVector);
}

void AApexTrafficCar::Smash(AActor* By, FVector Impulse)
{
	if (!bActive || bSmashed)
	{
		return;
	}
	bSmashed = true;
	DespawnTimer = DespawnDelay;

	// Debris keeps hitting the road/walls (WorldStatic/WorldDynamic) and other traffic (Vehicle) but ignores
	// racers (AApexVehicle's "ApexVehicle" profile is a PhysicsBody object),
	// so the car that smashed us blasts straight through instead of stopping dead.
	Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
	Body->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
	Body->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block); // other traffic: pile-ups

	Body->SetSimulatePhysics(true); // UE-API-CHECK: switching a kinematic root to simulated at runtime keeps attached visuals following
	Body->SetMassOverrideInKg(NAME_None, MassKg, true);
	Body->SetLinearDamping(0.1f);
	Body->SetAngularDamping(0.3f);
	Body->SetPhysicsLinearVelocity(KinematicVelocity);

	FVector Imp = Impulse;
	if (Imp.IsNearlyZero() && By)
	{
		FVector Dir = GetActorLocation() - By->GetActorLocation();
		Dir.Z = 0.f;
		Imp = (By->GetVelocity() - KinematicVelocity) * 0.8f + Dir.GetSafeNormal() * 800.f;
	}
	const float MassScale = FMath::Clamp(1300.f / MassKg, 0.35f, 1.2f);
	Imp *= MassScale;
	Imp.Z = FMath::Max(Imp.Z, 0.f) + FMath::FRandRange(500.f, 900.f) * MassScale;
	Imp = Imp.GetClampedToMaxSize(4500.f);
	Body->AddImpulse(Imp, NAME_None, true);

	const FVector Spin(FMath::FRandRange(-500.f, 500.f), FMath::FRandRange(-180.f, 180.f), FMath::FRandRange(-700.f, 700.f));
	Body->AddAngularImpulseInDegrees(Spin * MassScale, NAME_None, true);

	SetLightsOn(false);
	SetImportedWrecked(true);
	ApexSfx::Play(this, EApexSfx::Crash, GetActorLocation(), 0.9f);
}
