// NITRO RIFT — scripted driving for test runs (see ApexDriveTest.cpp).
#pragma once

#include "CoreMinimal.h"

class AApexVehicle;

namespace ApexDriveTest
{
	/** -ApexDrive=<file> is on the command line. */
	bool IsOn();
	/** Called by the player's car at the start of its tick: overrides the inputs with the script's and writes the log. */
	void Tick(AApexVehicle& Car, float DeltaSeconds);
}
