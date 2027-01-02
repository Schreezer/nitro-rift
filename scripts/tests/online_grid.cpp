#include "../../Game/Source/NeonApex/Private/ApexOnlineGrid.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace ApexOnlineGrid;
int main()
{
	constexpr float Road = 2200.f; // Neon Harbor start straight
	constexpr float Mirrors = 203.6f; // Sparrow car.json
	for (int n = 2; n <= MaxDrivers; ++n)
	{
		for (int i = 0; i < n; ++i)
		{
			const float y = Lateral(i, n, Road);
			assert(y == -Lateral(n - 1 - i, n, Road));
			assert(std::abs(y) + Mirrors * .5f + 90.f < Road * .5f);
			for (int j = 0; j < n; ++j)
			{
				if (i == j) { continue; }
				const float gap = Lateral(j, n, Road) - y;
				assert(std::abs(gap) > Mirrors + 50.f);
				assert(!Overlaps(0., gap, 0., true) && !Overlaps(0., gap, 0., false));
			}
		}
	}
	assert(Lateral(0, 2, Road) == -484.f && Lateral(1, 2, Road) == 484.f);
	assert(Overlaps(395., 0., 0., false) && !Overlaps(0., 0., 200., false));
	assert(Overlaps(0., -225., 0., true) && !Overlaps(0., -225., 0., false));

	constexpr int Lap = 565000;
	const int first = LiveOrder(true, 1, false, Lap, Lap);
	const int third = LiveOrder(true, 3, false, Lap, Lap);
	const int pending = LiveOrder(true, 0, false, Lap, Lap);
	const int near = LiveOrder(false, 0, false, Lap, Lap);
	const int grid = LiveOrder(false, 0, false, 0, Lap);
	const int lost = LiveOrder(false, 0, true, Lap - 1, Lap);
	assert(first < third && third < pending && pending < near && near < grid && grid < lost);
	assert(LiveOrder(false, 0, false, Lap + 100, Lap) == near);

	using Slots = std::array<int, MaxDrivers>;
	auto sorted = [](Slots places)
	{
		Slots order{7,6,5,4,3,2,1,0};
		std::sort(order.begin(), order.end(), [&](int a, int b) { return Before(places[a], a, places[b], b); });
		return order;
	};
	assert((sorted({0,3,1,3,5,0,1,0}) == Slots{2,6,1,3,4,0,5,7}));
	assert((sorted({0,0,0,0,0,0,0,1}) == Slots{7,0,1,2,3,4,5,6}));
	assert((sorted({}) == Slots{0,1,2,3,4,5,6,7}));
	std::puts("PASS online 2-8 lanes, wall clearance, ghost occlusion, live order, ties, walkover and DNFs");
}
