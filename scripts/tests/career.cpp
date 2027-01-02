#include "ApexCareer.h"
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace ApexCareer;

// Same policy as settlement, with explicit driver assumptions. No duplicate car compensation or spending.
static int RunTour(int Position, int PointsPerLap, bool Skills)
{
	int Bank = 5000, XP = 0, Level = 1, StarCount = 0;
	for (int i = 0; i < Count; ++i)
	{
		const auto& E = Tour[i];
		const int Drivers = E.Rivals + 1;
		const int PlaceInField = Position ? Position : Drivers;
		const int Score = PointsPerLap * E.Laps;
		const auto A = Settle(i, 0, PlaceInField, Drivers, E.Target == Skill::Score ? Score : Skills ? E.Goal : 0);
		StarCount += Stars(A.Added);
		Bank = Balance(Bank, RacePay(PositionPay(PlaceInField), Drivers, E.Laps) + ScorePay(Score, E.Laps) + A.Credits);
		XP += Experience(Score, PlaceInField, Drivers);
		while (Level < 50 && XP >= LevelThreshold(Level + 1)) { Bank += LevelBonus(++Level); }
		if (i == 0) { assert(Bank >= 5000 + 900 + 1050); }
		if (i == 1) { assert(Bank >= 8000); }
	}
	std::printf("position=%d points/lap=%d skills=%d stars=%d level=%d xp=%d bank=%d\n",
		Position, PointsPerLap, Skills, StarCount, Level, XP, Bank);
	return Bank;
}

int main()
{
	static_assert(Count == 12 && !Valid(-1) && !Valid(Count));
	static_assert(ScorePay(-10, 1) == 0 && ScorePay(INT_MAX, 2) == 2800);
	static_assert(RacePay(3000, 1, 1) == 450 && RacePay(3000, 8, 3) == 4300);
	static_assert(Experience(INT_MAX, 1, 8) == 3600 && Experience(0, 1, 1) == 100);
	static_assert(LevelThreshold(1) == 0 && LevelThreshold(3) == 2200 && LevelThreshold(50) == 284200);
	static_assert(Balance(5000, INT_MAX) == 999999999 && Balance(5000, INT_MIN) == 0);
	static_assert(!CanFit(0, 1.f, 12, 60000) && !CanFit(3, .5f, 12, 60000));
	static_assert(Meter(.92f, 2) == 1.f && !CanFit(2, .92f, 7, 60000));
	static_assert(TopSpeed(245.f, 3) == 260.f);
	assert(std::fabs(AccelTime(3.9f, 3) - 3.549f) < .0001f);
	for (int t = 0; t < 3; ++t)
	{
		assert(CanFit(t, .5f, RequiredClears(t), Cost(t)));
		assert(!CanFit(t, .5f, RequiredClears(t), Cost(t)-1));
		assert(!CanFit(t, .5f, RequiredClears(t)-1, Cost(t)));
	}
	assert(!Settle(-1, 0, 1, 3, INT_MAX).Credits && !Settle(Count, 0, 1, 3, 0).Credits);
	// Last in every field. Zero score, placement stars, skill stars and level bonuses.
	const int Expected[] = {1950, 1610, 1810};
	int Beginner = 0, BeginnerXP = 0;
	for (int i = 0; i < 3; ++i)
	{
		const int N = Tour[i].Rivals + 1;
		const auto Once = Settle(i, 0, N, N, 0);
		const int Earned = RacePay(PositionPay(N), N, Tour[i].Laps) + Once.Credits + ScorePay(0, Tour[i].Laps);
		assert(Earned == Expected[i] && Once.Mask == Finish);
		assert(!Settle(i, Once.Mask, N, N, 0).Credits);
		Beginner += Earned;
		BeginnerXP += Experience(0, N, N);
		std::printf("Finish-only %d earned=%d cumulative=%d bank=%d\n", i+1, Earned, Beginner, 5000 + Beginner);
	}
	assert(Expected[0] >= Cost(0) && Beginner == 5370 && BeginnerXP == 650 && BeginnerXP < LevelThreshold(2));
	assert(CanFit(1, 0.f, 3, Beginner - Cost(0)));
	int Total = 0;
	for (int i = 0; i < Count; ++i)
	{
		const auto& E = Tour[i];
		for (int j = 0; j < i; ++j) { assert(std::strcmp(E.Id, Tour[j].Id)); }
		assert(E.Laps >= 1 && E.Laps <= 3 && E.Rivals >= 2 && E.Rivals <= 7);
		assert(E.Place > 0 && E.Place <= E.Rivals && E.Goal > 0 && *SkillName(E.Target));
		assert((E.Prize != nullptr) == (i % 4 == 3));
		const int N = E.Rivals + 1;
		for (int PlaceInField : {0, N+1}) { assert(!Settle(i, 0, PlaceInField, N, INT_MAX).Added); }
		assert(!Settle(i, 0, 1, N-1, INT_MAX).Added);
		const auto Start = Settle(i, 0, N, N, E.Goal-1);
		assert(Start.Mask == Finish && Start.Credits == E.FirstClear && Start.Prize == bool(E.Prize));
		const auto Podium = Settle(i, Start.Mask, E.Place, N, E.Goal-1);
		const auto Trick = Settle(i, Podium.Mask, N, N, E.Goal);
		const auto Perfect = Settle(i, 0, 1, N, E.Goal);
		assert(Podium.Added == Place && Trick.Added == Challenge && Trick.Mask == 7);
		assert(Start.Credits + Podium.Credits + Trick.Credits == Perfect.Credits);
		assert(!Podium.Prize && !Trick.Prize);
		for (int p = 1; p <= N; ++p)
		{
			const auto Again = Settle(i, Trick.Mask, p, N, INT_MAX);
			assert(Again.Mask == 7 && !Again.Credits && !Again.Prize && !Again.Added);
		}
		Total += Perfect.Credits;
	}
	std::printf("All 36 one-time goals pay %d CR plus three cars\n", Total);
	const int Floor = RunTour(0, 0, false);
	const int Regular = RunTour(3, 3000, false);
	const int Expert = RunTour(1, 7000, true);
	assert(Floor > 20700 && Floor < Regular && Regular < Expert);
	assert(Expert < 8000 + 20000 + 22000 + 50000 + 60000);
}
