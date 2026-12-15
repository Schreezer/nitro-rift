#include "ApexRaceGameState.h"
#include "ApexVehicle.h"

AApexRaceGameState::AApexRaceGameState()
{
	PrimaryActorTick.bCanEverTick = false;
}

FApexRacerStanding* AApexRaceGameState::FindStanding(const AApexVehicle* Vehicle)
{
	if (!Vehicle)
	{
		return nullptr;
	}
	for (FApexRacerStanding& S : Standings)
	{
		if (S.Vehicle.Get() == Vehicle)
		{
			return &S;
		}
	}
	return nullptr;
}

const FApexRacerStanding* AApexRaceGameState::FindStanding(const AApexVehicle* Vehicle) const
{
	return const_cast<AApexRaceGameState*>(this)->FindStanding(Vehicle);
}

const FApexRacerStanding* AApexRaceGameState::GetPlayerStanding() const
{
	for (const FApexRacerStanding& S : Standings)
	{
		if (S.bIsPlayer)
		{
			return &S;
		}
	}
	return nullptr;
}
