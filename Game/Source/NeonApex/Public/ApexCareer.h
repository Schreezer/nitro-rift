// Shared by the race, garage, results and the offline economy tests. No engine dependencies.
#pragma once

namespace ApexCareer
{
enum class Skill { Score, Drift, Nitro, Pass, Roll, Spin, NearMiss, Takedown, Air };
constexpr const char* SkillName(Skill Target)
{
	switch (Target)
	{
	case Skill::Score: return "POINTS";
	case Skill::Drift: return "DRIFT PTS";
	case Skill::Nitro: return "PERFECT / SHOCK";
	case Skill::Pass: return "PASSES";
	case Skill::Roll: return "BARREL ROLL";
	case Skill::Spin: return "FLAT SPIN";
	case Skill::NearMiss: return "NEAR MISSES";
	case Skill::Takedown: return "TAKEDOWN";
	case Skill::Air: return "BIG AIR";
	}
	return "";
}

enum class Part { Engine, Grip, Boost };
struct Event
{
	const char* Id; // save key, stable if the presentation order changes
	const char* Title;
	bool Canyon;
	int Laps;
	int Rivals;
	bool Traffic;
	int Place;
	Skill Target;
	int Goal;
	int FirstClear;
	const char* Prize;
};

inline constexpr Event Tour[] = {
	{"grid",    "First lights",    false, 1, 2, false, 2, Skill::Score,     500,  900, nullptr},
	{"slide",   "Switchbacks",     true,  1, 3, false, 3, Skill::Drift,     250, 1100, nullptr},
	{"charge",  "Pulse timing",    false, 1, 4, false, 3, Skill::Nitro,       1, 1300, nullptr},
	{"breaker", "Split decision",  true,  1, 4, true,  2, Skill::Pass,        2, 1600, "hexrunner"},
	{"lift",    "Above the port",  false, 1, 5, true,  3, Skill::Air,         1, 1800, nullptr},
	{"roll",    "Corkscrew",       true,  1, 5, false, 3, Skill::Roll,        1, 2000, nullptr},
	{"thread",  "Close quarters",  false, 2, 5, true,  3, Skill::NearMiss,    3, 2200, nullptr},
	{"pivot",   "The long way",    true,  2, 6, true,  2, Skill::Spin,        1, 2500, "vanta"},
	{"rivals",  "Rival territory", false, 2, 7, true,  2, Skill::Takedown,    1, 2800, nullptr},
	{"tandem",  "Dust trail",      true,  2, 7, false, 2, Skill::Drift,    1200, 3100, nullptr},
	{"voltage", "Overdrive",       false, 2, 7, true,  1, Skill::Nitro,       3, 3500, nullptr},
	{"summit",  "Summit cup",      true,  3, 7, true,  1, Skill::Score,   10000, 4000, "novazero"}
};
inline constexpr int Count = sizeof(Tour) / sizeof(Tour[0]);
inline constexpr int Finish = 1, Place = 2, Challenge = 4;
constexpr int Stars(int Mask) { return (Mask & 1) + ((Mask >> 1) & 1) + ((Mask >> 2) & 1); }
constexpr bool Valid(int Index) { return Index >= 0 && Index < Count; }
constexpr int PlacePay(int Index) { return 500 + 250 * (Index / 4); }
constexpr int SkillPay(int Index) { return 750 + 500 * (Index / 4); }

struct Award { int Mask; int Added; int Credits; bool Prize; };
constexpr Award Settle(int Index, int Previous, int Position, int Drivers, int Progress)
{
	if (!Valid(Index) || Drivers != Tour[Index].Rivals + 1 || Position < 1 || Position > Drivers)
	{
		return {Previous, 0, 0, false};
	}
	const Event& E = Tour[Index];
	const int Earned = Finish | (Position <= E.Place ? Place : 0) | (Progress >= E.Goal ? Challenge : 0);
	const int Added = Earned & ~Previous;
	return {Previous | Earned, Added, ((Added & Finish) ? E.FirstClear : 0)
		+ ((Added & Place) ? PlacePay(Index) : 0) + ((Added & Challenge) ? SkillPay(Index) : 0),
		(Added & Finish) != 0 && E.Prize != nullptr};
}

// No first-place windfall for a solo practice lap. Cap repeatable trick farming per lap.
constexpr int PositionPay(int Position)
{
	return Position == 1 ? 3000 : Position == 2 ? 2000 : Position == 3 ? 1500 : 600;
}
constexpr int Experience(int Score, int Position, int Drivers)
{
	const int Placing = Drivers == 1 ? 100 : Position == 1 ? 600 : Position == 2 ? 450 : Position == 3 ? 350 : 150;
	return (Score < 0 ? 0 : Score > 15000 ? 15000 : Score) / 5 + Placing;
}
constexpr int LevelThreshold(int Level)
{
	const int L = Level - 1;
	return 1000 * L + 100 * L * (L - 1);
}
constexpr int LevelBonus(int Level) { return Level * 250; }
constexpr int RacePay(int PlaceBonus, int Drivers, int Laps)
{
	const int Base = Drivers <= 1 ? 450 : PlaceBonus * (Drivers < 4 ? 70 : Drivers < 7 ? 85 : 100) / 100;
	return Base + (Laps - 1) * (Drivers <= 1 ? 250 : 650);
}
constexpr int ScorePay(int Score, int Laps)
{
	return Score < 0 ? 0 : (Score / 10 > 1400 * Laps ? 1400 * Laps : Score / 10);
}
constexpr float TopSpeed(float Stock, int Tier) { return Stock + 5.f * Tier; }
constexpr float AccelTime(float Stock, int Tier) { return Stock * (1.f - 0.03f * Tier); }
constexpr int Cost(int Tier) { return Tier == 0 ? 900 : Tier == 1 ? 2100 : Tier == 2 ? 3900 : 0; }
constexpr int RequiredClears(int Tier) { return Tier == 0 ? 0 : Tier == 1 ? 3 : 7; }
constexpr float Meter(float Stock, int Tier)
{
	const float Value = Stock + 0.05f * Tier;
	return Value < 1.f ? Value : 1.f;
}
constexpr bool CanFit(int Tier, float Stock, int Clears, int Credits)
{
	return Cost(Tier) > 0 && Meter(Stock, Tier) < 1.f && Clears >= RequiredClears(Tier) && Credits >= Cost(Tier);
}
constexpr int Balance(int Bank, int Change)
{
	const long long Total = static_cast<long long>(Bank) + Change;
	return Total < 0 ? 0 : Total > 999999999 ? 999999999 : static_cast<int>(Total);
}
}
