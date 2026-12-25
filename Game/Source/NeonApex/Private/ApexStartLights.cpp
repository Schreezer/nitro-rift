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
	static const FName Slots[4] = { TEXT("M_StartLamp_1"), TEXT("M_StartLamp_2"), TEXT("M_StartLamp_3"), TEXT("M_StartLamp_Go") };
	for (int32 i = 0; i < 4; ++i)
	{
		const int32 Slot = Rig->GetMaterialIndex(Slots[i]);
		Lens[i] = Slot != INDEX_NONE ? Rig->CreateDynamicMaterialInstance(Slot) : nullptr;
	}
	Show(0, false);
}

void AApexStartLights::Show(int32 RedGroups, bool bGo)
{
	const int32 Code = bGo ? 8 : RedGroups;
	if (Code == Shown)
	{
		return;
	}
	Shown = Code;
	for (int32 i = 0; i < 4; ++i)
	{
		if (Lens[i])
		{
			const bool bOn = i == 3 ? bGo : (!bGo && i < RedGroups);
			Lens[i]->SetScalarParameterValue(TEXT("Lit"), bOn ? 1.f : 0.f);
		}
	}
	UE_LOG(LogApex, Verbose, TEXT("ApexStartLights: %d red, go %d"), RedGroups, bGo ? 1 : 0);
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
		GoTime = 0.f;
		Show(4 - FMath::Clamp(Mode->GetCountdownNumber(), 1, 3), false);
		break;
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
