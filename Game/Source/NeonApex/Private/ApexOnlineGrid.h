// Engine-independent online grid and classification rules. Distances in centimetres.
#pragma once

namespace ApexOnlineGrid
{
	constexpr int MaxDrivers = 8;

	// One flat row. Keep the duel lanes, and share the 22 m straight evenly for larger rooms.
	// At eight this leaves 194 cm from the outer car's centre to the barrier.
	constexpr float Lateral(int Slot, int Count, float Width)
	{
		const float Pitch = Count == 2 ? Width * .44f : Width / (Count + .5f);
		return (Slot - .5f * (Count - 1)) * Pitch;
	}

	// A Sparrow is 404 x 204 x 143 cm including mirrors. Leave some hysteresis
	// without hiding a neighbouring grid lane even when reappearing after a stall.
	constexpr bool Overlaps(double Forward, double Side, double Up, bool Hidden)
	{
		const double Length = Hidden ? 460. : 420.;
		const double Width = Hidden ? 240. : 210.;
		return Forward > -Length && Forward < Length && Side > -Width && Side < Width && Up > -175. && Up < 175.;
	}

	// Smaller sorts first. Confirmed finishers precede a pending local finish,
	// then cars on course (whole centimetres), then missing drivers.
	constexpr int LiveOrder(bool Finished, int Place, bool Stale, int Progress, int Lap)
	{
		if (Finished) { return Place > 0 ? Place : MaxDrivers + 1; }
		const int OnCourse = Progress < Lap ? Progress : Lap;
		return MaxDrivers + 2 + Lap - (Stale ? -1 : OnCourse);
	}

	// An unclassified driver (0) follows every placed driver. Equal places are
	// distinct rows ordered by slot, never array indices derived from place.
	constexpr bool Before(int PlaceA, int SlotA, int PlaceB, int SlotB)
	{
		if (PlaceA == PlaceB) { return SlotA < SlotB; }
		return PlaceB == 0 || (PlaceA != 0 && PlaceA < PlaceB);
	}
}
