// NITRO RIFT — see ApexGroveLight.h.
#include "ApexGroveLight.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

#include "ApexCatalog.h"
#include "ApexEnvironment.h"
#include "ApexTypes.h"
#include "ApexVideo.h"

namespace ApexGroveLocal
{
	TAutoConsoleVariable<int32> CVarSunBeams(TEXT("apex.World.SunBeams"), -1,
		TEXT("Sun beams in the canyon groves. -1: by quality preset (High and Ultra 2, Medium and iOS 1, Low 0), 0: none, 1: soft shafts, 2: volumetric fog."));

	TAutoConsoleVariable<float> CVarBeamGain(TEXT("apex.World.SunBeamGain"), 1.f, TEXT("Brightness of the soft shafts (1 = as authored)."));
	/** Inside real volumetric fog the shafts only draw the brightest gaps in. */
	constexpr float ShaftStrength = 11.f;
	constexpr float ShaftStrengthInFog = 8.f;

	const TCHAR* ShaftMaterialPath = TEXT("/Game/NeonApex/Materials/World/M_Apex_SunShaft.M_Apex_SunShaft");

	/** Full mist up to Inner from the nearest point of a grove, none from Outer on (cm). */
	constexpr float Inner = 6000.f;
	constexpr float Outer = 22000.f;
}
using namespace ApexGroveLocal;

AApexGroveLight::AApexGroveLight()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

EApexBeamMode AApexGroveLight::WantedMode()
{
	int32 M = CVarSunBeams.GetValueOnGameThread();
	if (M < 0)
	{
		const int32 Quality = ApexVideo::GetQuality();
		M = PLATFORM_IOS ? (Quality >= 1 ? 1 : 0) : FMath::Min(Quality, 2);
	}
	return EApexBeamMode(FMath::Clamp(M, 0, 2));
}

void AApexGroveLight::Init(AApexEnvironment* InEnvironment, const TArray<FVector>& InSpots, const TArray<FVector>& Gaps, const FVector& SunDir, const FLinearColor& SunColor)
{
	Environment = InEnvironment;
	Spots = InSpots;
	UStaticMesh* Mesh = ApexAssets::LoadMesh(ApexConst::CylinderMesh);
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, ShaftMaterialPath);
	if (Mesh && Material && Gaps.Num() > 0)
	{
		Shafts = NewObject<UInstancedStaticMeshComponent>(this, TEXT("SunShafts"));
		Shafts->SetupAttachment(RootComponent);
		Shafts->SetMobility(EComponentMobility::Movable);
		Shafts->SetStaticMesh(Mesh);
		ShaftMaterial = UMaterialInstanceDynamic::Create(Material, this);
		ShaftMaterial->SetVectorParameterValue(TEXT("SunDirection"), FLinearColor(SunDir));
		Shafts->SetMaterial(0, ShaftMaterial);
		Shafts->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Shafts->SetCastShadow(false);
		Shafts->SetCanEverAffectNavigation(false);
		Shafts->bAffectDistanceFieldLighting = false;
		Shafts->bAffectDynamicIndirectLighting = false;
		Shafts->bReceivesDecals = false;
		Shafts->SetNumCustomDataFloats(1);
		Shafts->SetCullDistances(18000, 26000);
		Shafts->SetVisibility(false);
		Shafts->RegisterComponent();
		// From the gap down to the ground along the light. The cylinder is 100 cm high and wide, about its middle.
		const FQuat Along = FRotationMatrix::MakeFromZ(-SunDir).ToQuat();
		for (int32 I = 0; I < Gaps.Num(); ++I)
		{
			const float R = FMath::Frac(FMath::Sin((float)I * 12.9898f) * 43758.547f);
			const float Length = FMath::Lerp(3800.f, 6200.f, R);
			const float Width = FMath::Lerp(130.f, 520.f, FMath::Square(FMath::Frac(R * 7.31f)));
			const int32 Index = Shafts->AddInstance(FTransform(Along, Gaps[I] + SunDir * (Length * 0.42f), FVector(Width, Width, Length) / 100.f), true);
			Shafts->SetCustomDataValue(Index, 0, R, false);
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexGroveLight: %d spots, %d gaps, shafts %s"), Spots.Num(), Gaps.Num(), Shafts ? TEXT("ready") : TEXT("missing"));
}

void AApexGroveLight::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	AApexEnvironment* Env = Environment.Get();
	const APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	if (!Env || !PC || !PC->PlayerCameraManager || Spots.Num() == 0)
	{
		return;
	}
	const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
	double Nearest = TNumericLimits<double>::Max();
	for (const FVector& S : Spots)
	{
		Nearest = FMath::Min(Nearest, FVector::DistSquared(Eye, S));
	}
	const EApexBeamMode Mode = WantedMode();
	const float Near = 1.f - FMath::SmoothStep(Inner, Outer, (float)FMath::Sqrt(Nearest));
	if (Shafts)
	{
		Shafts->SetVisibility(Mode != EApexBeamMode::None);
		ShaftMaterial->SetScalarParameterValue(TEXT("Strength"), (Mode == EApexBeamMode::Volumetric ? ShaftStrengthInFog : ShaftStrength) * CVarBeamGain.GetValueOnGameThread());
	}
	// In steps: every change makes the fog's render state again.
	const float Want = Mode == EApexBeamMode::Volumetric ? FMath::RoundToFloat(Near * 48.f) / 48.f : 0.f;
	if (Want != Shown)
	{
		Shown = Want;
		Env->SetGroveMist(Want);
	}
}
