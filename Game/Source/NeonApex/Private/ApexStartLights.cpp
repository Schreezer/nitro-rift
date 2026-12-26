#include "ApexStartLights.h"
#include "ApexRaceGameMode.h"
#include "ApexTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace ApexStartLightsInternal
{
	constexpr float GreenSeconds = 4.f;
	constexpr float SecondColumn = 0.45f;   // seconds into a count before its second column lights
}

AApexStartLights::AApexStartLights()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 1.f / 30.f;
	Rig = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Rig"));
	SetRootComponent(Rig);
	Rig->SetMobility(EComponentMobility::Movable);
	Rig->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Rig->SetCastShadow(false);
	Rig->SetCanEverAffectNavigation(false);
	Rig->SetGenerateOverlapEvents(false);
}

void AApexStartLights::Configure(UStaticMesh* Mesh)
{
	if (!Mesh)
	{
		return;
	}
	Rig->SetStaticMesh(Mesh);
	static const FName Slots[NumColumns + 1] = { TEXT("M_StartLamp_1"), TEXT("M_StartLamp_2"), TEXT("M_StartLamp_3"), TEXT("M_StartLamp_4"), TEXT("M_StartLamp_5"), TEXT("M_StartLamp_Go") };
	for (int32 i = 0; i <= NumColumns; ++i)
	{
		const int32 Slot = Rig->GetMaterialIndex(Slots[i]);
		Lens[i] = Slot != INDEX_NONE ? Rig->CreateDynamicMaterialInstance(Slot) : nullptr;
	}
	Show(0, false);
}

void AApexStartLights::Show(int32 RedColumns, bool bGo)
{
	const int32 Code = bGo ? 8 : RedColumns;
	if (Code == Shown)
	{
		return;
	}
	Shown = Code;
	for (int32 i = 0; i <= NumColumns; ++i)
	{
		if (Lens[i])
		{
			const bool bOn = i == NumColumns ? bGo : (!bGo && i < RedColumns);
			Lens[i]->SetScalarParameterValue(TEXT("Lit"), bOn ? 1.f : 0.f);
		}
	}
	UE_LOG(LogApex, Verbose, TEXT("ApexStartLights: %d red, go %d"), RedColumns, bGo ? 1 : 0);
}

void AApexStartLights::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const AApexRaceGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AApexRaceGameMode>() : nullptr;
	if (!Mode)
	{
		return;
	}
	switch (Mode->GetPhase())
	{
	case EApexRacePhase::Countdown:
	{
		// Column by column from the driver's left, like the real thing: two on "3", two more on "2", the fifth on "1", then all out.
		GoTime = 0.f;
		const int32 Number = FMath::Clamp(Mode->GetCountdownNumber(), 1, 3);
		SinceNumber = Number == LastNumber ? SinceNumber + DeltaSeconds : 0.f;
		LastNumber = Number;
		Show(FMath::Min((3 - Number) * 2 + (SinceNumber >= ApexStartLightsInternal::SecondColumn ? 2 : 1), NumColumns), false);
		break;
	}
	case EApexRacePhase::Racing:
		if (GoTime >= 0.f && GoTime < ApexStartLightsInternal::GreenSeconds)
		{
			GoTime += DeltaSeconds;
			Show(0, true);
		}
		else
		{
			Show(0, false);
		}
		break;
	default:
		Show(0, false);
		break;
	}
}
