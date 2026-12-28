// NITRO RIFT — scripted driving for test runs (see ApexDriveTest.cpp).
#pragma once

#include "CoreMinimal.h"

class AApexVehicle;

namespace ApexDriveTest
{
	/** -ApexDrive=<file> is on the command line. */
	bool IsOn();
	/** Called by the player's car at the start of its tick: records player inputs or overrides them with the script. */
	void Tick(AApexVehicle& Car, float DeltaSeconds, float PlayerSteer, float PlayerRoll);
}
