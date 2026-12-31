// NEON APEX — hand-authored track layouts (system 3: track & world).
//
// Every control point below was designed on paper first (turtle path of straights + constant-radius arcs, then
// subdivided so neighbouring spacing never jumps by more than ~1.8x, which keeps Unreal's uniform Catmull-Rom
// spline from overshooting), then checked offline for: loop closure, minimum radius, grade, plan-view conflicts
// (no two stretches closer than their half-widths + 12 m unless >= 12 m apart vertically), banking sign vs. turn
// direction, and the straight run after every jump. AApexTrack::ValidateLayout() re-checks all of it at runtime.
//
// Coordinates are written in METRES for readability and converted to centimetres by P().
// X east, Y south, Z up. Turning right = yaw increasing. BankDeg > 0 lowers the right edge.
#include "ApexTrackLayouts.h"

namespace
{
	[[maybe_unused]] constexpr uint8 F_Ramp          = EApexTrackFlag::Ramp;
	[[maybe_unused]] constexpr uint8 F_BigJump       = EApexTrackFlag::BigJump;
	[[maybe_unused]] constexpr uint8 F_BarrelRoll    = EApexTrackFlag::BarrelRoll;
	[[maybe_unused]] constexpr uint8 F_BoostPad      = EApexTrackFlag::BoostPad;
	[[maybe_unused]] constexpr uint8 F_NoWall        = EApexTrackFlag::NoWall;
	[[maybe_unused]] constexpr uint8 F_Tunnel        = EApexTrackFlag::Tunnel;
	[[maybe_unused]] constexpr uint8 F_ShortcutStart = EApexTrackFlag::ShortcutStart;
	[[maybe_unused]] constexpr uint8 F_ShortcutEnd   = EApexTrackFlag::ShortcutEnd;

	/** Control point from metres: X, Y, Z, full width, bank (deg), flags, feature lateral (m), feature length (m). */
	FApexTrackPoint P(double X, double Y, double Z, double W, double Bank, uint8 Flags, double Lat = 0.0, double Len = 0.0)
	{
		FApexTrackPoint Pt;
		Pt.Location = FVector(X * 100.0, Y * 100.0, Z * 100.0);
		Pt.Width = (float)(W * 100.0);
		Pt.BankDeg = (float)Bank;
		Pt.Flags = Flags;
		Pt.FeatureLateral = (float)(Lat * 100.0);
		Pt.FeatureLength = (float)(Len * 100.0);
		return Pt;
	}

	int32 FindFlag(const TArray<FApexTrackPoint>& Points, uint8 Flag, int32 Occurrence = 0)
	{
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			if ((Points[i].Flags & Flag) && Occurrence-- == 0)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	// -----------------------------------------------------------------------------------------------------
	// NEON HARBOR — ~5.6 km night loop, clockwise. Ground at Z = 0, bay water at -2.5 m.
	//
	//  0.0 km  Start / finish under the arch on the waterfront boulevard (22 m wide). Two boost pads.
	//  0.5 km  Banked right sweeper (r 180 m, 9 deg) climbing onto the bay expressway (+19 m), over the water.
	//  0.8 km  Expressway straight south with a centre boost pad 14 m before tower A, run-up to...
	//  0.9 km  ROOFTOP LEAP: the expressway narrows to 15.2 m over the roof of tower A (SM_SP_Rooftop_Takeoff), 3 m
	//          lip at 10 deg, 42 m gap to tower B over the water, then B's roof and the 440 m sky-deck runout
	//          (B-local X 100..540 m; z linear from the lip to pt 12 = the runout's `exit`, so the straight imported
	//          deck fits the road). 640 m straight after the lip with 3.5 m catch fences. The sweeper was r 240 m and
	//          the corner after the runout r 165 m: both tightened so the 220 m longer deck (asset f33705d) still ends
	//          on the straight (pt 12, 58 m before the corner; the start boost pad 2 moved to X 380 to space the points).
	//  1.6 km  Descending right-hander (r 155 m) down to the dock.
	//  1.8 km  Fork: CONTAINER YARD SHORTCUT goes straight on the left; the main road bulges north around a
	//          dock basin (4 x 45 deg sweepers) and over the BARREL-ROLL ramp under the crane gantry.
	//  3.0 km  Shortcut rejoins; right-hander (r 170 m) north into the trench.
	//  3.3 km  BAY TUNNEL: 7% trench down to -12 m, 675 m enclosed straight under the water with neon ribs.
	//  4.3 km  Trench back up, HAIRPIN right (r 62 m) at the top of the boulevard.
	//  4.6 km  Banked left sweeper (r 150 m, 8 deg) onto the boulevard, side kicker, finish.
	// -----------------------------------------------------------------------------------------------------
	FApexTrackLayout MakeNeonHarbor()
	{
		FApexTrackLayout L;
		L.Id = FName(TEXT("neon_harbor"));
		L.Style = EApexSceneryStyle::Harbor;
		L.GroundZ = 0.f;
		L.bTerrainFollowsRoad = false;
		L.TerrainNearGradeBand = 800.f;
		L.TerrainNoiseAmplitude = 40.f;
		L.bBridgePillars = true;
		L.WaterZ = -250.f;
		L.SeabedZ = -2200.f;
		// West bay (over the tunnel) and east bay (under the expressway and the jump gap). Kept clear of both
		// tunnel trenches and the boulevard so the water plane never floats over open road.
		L.WaterRects.Add(FBox2D(FVector2D(-105000.f, 6000.f), FVector2D(56000.f, 60000.f)));
		L.WaterRects.Add(FBox2D(FVector2D(56000.f, 6000.f), FVector2D(140000.f, 70500.f)));

		L.Points = {
		P(    0.0,     0.0,   2.5, 22.0,  0.0, 0),
		P(  110.0,     0.0,   2.5, 22.0,  0.0, F_BoostPad, -5.0, 0.0),
		P(  380.0,     0.0,   2.5, 22.0,  0.0, F_BoostPad, 5.0, 0.0),
		P(  490.0,     0.0,   2.5, 22.0,  3.1, 0),
		P(  558.9,    13.7,   4.7, 21.5,  9.0, 0),
		P(  617.3,    52.7,   9.8, 21.0,  9.0, 0),
		P(  656.3,   111.1,  15.4, 20.5,  9.0, 0),
		P(  670.0,   180.0,  19.0, 20.0,  3.1, 0),
		P(  670.0,   262.0,  20.2, 15.6,  0.0, F_BoostPad),
		P(  670.0,   330.0,  21.0, 15.2,  0.0, F_BigJump, 0.0, 42.0),
		P(  670.0,   600.0, 20.30, 15.2,  0.0, 0),
		P(  670.0,   810.0, 19.76, 15.2,  0.0, 0),
		P(  670.0,   912.0,  19.5, 16.0,  0.0, 0),
		P(  670.0,   970.0,  17.8, 20.0,  2.8, 0),
		P(  658.2,  1029.3,  15.6, 20.0,  8.0, 0),
		P(  624.6,  1079.6,  13.2, 20.0,  8.0, 0),
		P(  574.3,  1113.2,  10.6, 20.0,  8.0, 0),
		P(  515.0,  1125.0,   8.0, 20.0,  2.8, F_ShortcutStart),
		P(  435.0,  1125.0,   4.0, 20.0,  1.8, 0),
		P(  350.8,  1108.3,   3.2, 20.0,  5.0, 0),
		P(  279.4,  1060.6,   3.0, 20.0,  1.8, 0),
		P(  244.1,  1025.2,   3.0, 20.0, -1.8, 0),
		P(  172.7,   977.5,   3.0, 20.0, -5.0, 0),
		P(   88.5,   960.8,   3.0, 20.0, -1.8, 0),
		P(   -6.5,   960.8,   3.0, 20.0,  0.0, F_BarrelRoll, 5.0, 0.0),
		P( -123.3,   960.8,   3.0, 20.0,  0.0, 0),
		P( -211.5,   960.8,   3.0, 20.0, -1.8, 0),
		P( -295.7,   977.5,   3.0, 20.0, -5.0, 0),
		P( -367.0,  1025.2,   3.0, 20.0, -1.8, 0),
		P( -402.4,  1060.6,   3.0, 20.0,  1.8, 0),
		P( -473.8,  1108.3,   3.0, 20.0,  5.0, 0),
		P( -558.0,  1125.0,   3.0, 20.0,  1.8, 0),
		P( -623.0,  1125.0,   2.8, 20.0,  0.2, F_ShortcutEnd),
		P( -678.0,  1125.0,   2.5, 20.0,  2.8, 0),
		P( -743.0,  1112.1,   2.2, 20.0,  8.0, 0),
		P( -798.2,  1075.2,   1.8, 20.0,  8.0, 0),
		P( -835.0,  1020.1,   1.2, 20.0,  8.0, 0),
		P( -848.0,   955.0,   0.5, 20.0,  2.8, 0),
		P( -848.0,   851.0,  -4.4, 20.0,  0.0, 0),
		P( -848.0,   695.0, -12.0, 20.0,  0.0, F_Tunnel),
		P( -848.0,   560.0, -12.0, 20.0,  0.0, F_Tunnel),
		P( -848.0,   425.0, -12.0, 20.0,  0.0, F_Tunnel),
		P( -848.0,   290.0, -12.0, 20.0,  0.0, F_Tunnel),
		P( -848.0,   155.0, -12.0, 20.0,  0.0, F_Tunnel),
		P( -848.0,    20.0, -12.0, 20.0,  0.0, F_Tunnel),
		P( -848.0,   -91.8,  -6.5, 20.0,  0.0, 0),
		P( -848.0,  -164.6,  -0.8, 20.0,  0.0, 0),
		P( -848.0,  -211.4,   1.5, 20.0,  1.1, 0),
		P( -848.0,  -240.0,   2.0, 20.0,  2.1, 0),
		P( -843.2,  -263.7,   2.0, 20.0,  4.5, 0),
		P( -829.8,  -283.8,   2.0, 20.0,  6.0, 0),
		P( -809.7,  -297.3,   2.0, 20.0,  6.0, 0),
		P( -786.0,  -302.0,   2.0, 20.0,  6.0, 0),
		P( -762.2,  -297.3,   2.0, 20.0,  6.0, 0),
		P( -742.1,  -283.8,   2.0, 20.0,  6.0, 0),
		P( -728.7,  -263.7,   2.0, 20.0,  4.5, 0),
		P( -724.0,  -240.0,   2.0, 20.0,  2.1, 0),
		P( -724.0,  -205.3,   2.0, 20.4,  0.9, 0),
		P( -724.0,  -150.0,   2.0, 21.0, -2.8, 0),
		P( -712.5,   -92.6,   2.1, 21.2, -8.0, 0),
		P( -680.0,   -43.9,   2.2, 21.5, -8.0, 0),
		P( -631.4,   -11.4,   2.4, 21.8, -8.0, 0),
		P( -574.0,     0.0,   2.5, 22.0, -2.8, 0),
		P( -481.3,     0.0,   2.5, 22.0,  0.0, 0),
		P( -330.0,     0.0,   2.5, 22.0,  0.0, F_Ramp, -5.5, 0.0),
		P( -165.0,     0.0,   2.5, 22.0,  0.0, 0),
		};

		// Container-yard shortcut: left fork, ~1130 m vs 1224 m of main road (saves ~95 m). SC1..SC2 narrow to 9.6 m
		// through the imported SM_SP_ContainerYard channel, whose tipped-container kicker (lip 5.35 m, 14 deg, 7.6 m
		// wide on the centre line) replaces the old procedural kicker + container obstacle at SC2.
		// SC0..SC6 are one straight line at a constant 0.29 % fall: the yard (pivot 5 m past SC1, fitted to that chord)
		// and its 530 m SM_SP_ContainerYard_Runout (yard X 160..690 m, level in the yard's frame) lie in the ribbon's
		// own plane, so the runout deck sits on the road and its exit (yard X 690 m, ~X -475 m) meets the 16 m road
		// 5 m before SC6. No walls from SC2 to SC6: the runout carries its own catch fences, stacks and exit funnel.
		// The line runs at Y 1140, which is where the parallel anchors sit at both ends (main road Y 1125 + 6 + 10 - 1
		// m), so the branch and the rejoin are straight lane splits with no S-bend: at Y 1160 / 1148 the S-bend from
		// SC6 into the rejoin anchor tightened to a ~70 m radius in its last metres and a 200 km/h car ran wide into the
		// wall at the merge (run rvr: MIRAGE at 3005 m). SC6 -> rejoin anchor is 93 m of straight road.
		FApexShortcutLayout S;
		S.BranchPoint = FindFlag(L.Points, F_ShortcutStart);
		S.RejoinPoint = FindFlag(L.Points, F_ShortcutEnd);
		S.Side = -1.f;
		S.Width = 1200.f;
		S.ParallelLength = 5000.f;
		S.Points = {
			P( 340.0, 1140.0, 5.348, 12.0, 0.0, 0),
			P( 220.0, 1140.0, 5.000,  9.6, 0.0, 0),
			P(  90.0, 1140.0, 4.623,  9.6, 0.0, F_NoWall),
			P( -40.0, 1140.0, 4.245, 12.0, 0.0, F_NoWall),
			P(-170.0, 1140.0, 3.868, 12.0, 0.0, F_NoWall),
			P(-310.0, 1140.0, 3.462, 12.0, 0.0, F_NoWall),
			P(-480.0, 1140.0, 2.968, 16.0, 0.0, F_NoWall),
		};
		L.Shortcuts.Add(S);

		FApexTrackTheme& T = L.Theme;
		T.bNight = true;
		T.RoadColor = FLinearColor(0.036f, 0.038f, 0.045f);
		T.WallColor = FLinearColor(0.02f, 0.022f, 0.03f);
		T.UndersideColor = FLinearColor(0.04f, 0.042f, 0.05f);
		T.BuildingColor = FLinearColor(0.02f, 0.024f, 0.035f);
		T.GroundColor = FLinearColor(0.025f, 0.026f, 0.032f);
		T.WaterColor = FLinearColor(0.003f, 0.01f, 0.025f);
		T.RockColor = FLinearColor(0.05f, 0.05f, 0.06f);
		T.GlowPrimary = FLinearColor(0.0f, 0.85f, 1.0f);
		T.GlowSecondary = FLinearColor(1.0f, 0.06f, 0.65f);
		T.GlowAccent = FLinearColor(1.0f, 0.5f, 0.03f);
		T.GlowStrength = 6.f;
		// Moon in the north-west, light travelling south-east. A big soft source angle reads as a moon disc.
		T.SunElevationDeg = 28.f;
		T.SunAzimuthDeg = 135.f;
		T.SunColor = FLinearColor(0.55f, 0.65f, 1.0f);
		T.SunIntensityLux = 4.f;
		T.SunSourceAngleDeg = 2.0f;
		T.SkyLuminanceFactor = FLinearColor(0.025f, 0.03f, 0.07f);
		T.SkyLightIntensity = 1.9f;
		T.SkyLowerHemisphere = FLinearColor(0.01f, 0.008f, 0.02f);
		// Clear night air with a haze that only builds over the far city: the near-neutral blue-grey of a port, not a violet veil.
		T.FogColor = FLinearColor(0.0265f, 0.0360f, 0.0560f);
		T.FogDirectionalColor = FLinearColor(0.055f, 0.066f, 0.095f);
		T.FogDensity = 0.018f;
		T.FogHeightFalloff = 0.12f;
		T.FogStartDistance = 1500.f;
		T.VolumetricFogExtinction = 0.55f;
		T.VolumetricFogAlbedo = FColor(225, 224, 228);
		T.bVolumetricClouds = false;
		T.ExposureEV100 = 1.0f;
		T.BloomIntensity = 1.2f;
		T.LensFlareIntensity = 0.5f;
		T.WhiteTemp = 5800.f;
		T.Saturation = 1.1f;
		return L;
	}

	// -----------------------------------------------------------------------------------------------------
	// SOLAR CANYON — ~7.0 km sunset loop, clockwise, 24 m wide. Terrain follows the road (embankments, cuts,
	// ravines under the jump gaps).
	//
	//  0.0 km  Start / finish at the foot of the long downhill. Two boost pads.
	//  0.3 km  Wide banked right sweeper (r 320 m) climbing onto MESA ONE (+40 m).
	//  1.1 km  MESA JUMP ONE: 70 m gap over a ravine, 310 m straight landing run.
	//  1.4 km  Left sweeper (r 260 m) down to the canyon floor road.
	//  1.9 km  Fork: CLIFFSIDE SHORTCUT on the right climbs a narrow ledge (+10 m) along a mesa face with two
	//          tight 95 m corners and a boost pad, through the CONSTRUCTION SITE on its straight climb (plank ramp up
	//          through level 1, kicker off the slab edge); the main road sweeps round the mesa (two right-handers).
	//  2.8 km  Rejoin, then BARREL-ROLL ONE on the long westward straight.
	//  3.5 km  Fast S-bend (r 400 m), climb onto MESA TWO.
	//  4.1 km  MESA JUMP TWO: 55 m gap, 320 m landing run.
	//  4.5 km  Right sweeper (r 320 m) onto the long climb north to the rim; BARREL-ROLL TWO halfway up.
	//  6.2 km  Rim sweeper (r 300 m) and the long downhill finish straight (9%) with the BREAKTHROUGH BILLBOARD
	//          (launch ramp set piece on the left half, smashable panel across the road 24 m on).
	// -----------------------------------------------------------------------------------------------------
	FApexTrackLayout MakeSolarCanyon()
	{
		FApexTrackLayout L;
		L.Id = FName(TEXT("solar_canyon"));
		L.Style = EApexSceneryStyle::Canyon;
		L.GroundZ = 0.f;
		L.bTerrainFollowsRoad = true;
		L.TerrainNearGradeBand = 100000.f;
		L.TerrainNoiseAmplitude = 500.f;
		L.bBridgePillars = false;
		L.WaterZ = -100000.f;
		L.SeabedZ = -100000.f;

		L.Points = {
		P(    0.0,     0.0,   3.0, 24.0,  0.0, 0),
		P(   90.0,     0.0,   3.0, 24.0,  0.0, F_BoostPad, -6.0, 0.0),
		P(  210.0,     0.0,   3.0, 24.0,  0.0, F_BoostPad, 6.0, 0.0),
		P(  300.0,     0.0,   3.0, 24.0,  2.8, 0),
		P(  422.5,    24.4,   5.0, 24.0,  8.0, 0),
		P(  526.3,    93.7,  10.0, 24.0,  8.0, 0),
		P(  595.6,   197.5,  16.8, 24.0,  8.0, 0),
		P(  620.0,   320.0,  24.0, 24.0,  2.8, 0),
		P(  620.0,   510.0,  38.0, 24.0,  0.0, 0),
		P(  620.0,   610.0,  40.0, 24.0,  0.0, F_BigJump, 0.0, 70.0),
		P(  620.0,   772.8,  38.9, 24.0,  0.0, 0),
		P(  620.0,   920.0,  37.0, 24.0, -2.4, 0),
		P(  639.8,  1019.5,  35.2, 24.0, -7.0, 0),
		P(  696.2,  1103.8,  32.9, 24.0, -7.0, 0),
		P(  780.5,  1160.2,  30.9, 24.0, -7.0, 0),
		P(  880.0,  1180.0,  30.0, 24.0, -2.4, 0),
		P( 1040.0,  1180.0,  30.0, 24.0,  0.0, F_ShortcutStart),
		P( 1110.0,  1180.0,  30.0, 24.0,  2.8, 0),
		P( 1182.7,  1194.5,  29.6, 24.0,  8.0, 0),
		P( 1244.4,  1235.6,  28.6, 24.0,  8.0, 0),
		P( 1285.5,  1297.3,  27.3, 24.0,  8.0, 0),
		P( 1300.0,  1370.0,  26.0, 24.0,  2.8, 0),
		P( 1300.0,  1480.0,  24.0, 24.0,  2.8, 0),
		P( 1284.8,  1556.5,  22.7, 24.0,  8.0, 0),
		P( 1241.4,  1621.4,  21.4, 24.0,  8.0, 0),
		P( 1176.5,  1664.8,  20.4, 24.0,  8.0, 0),
		P( 1100.0,  1680.0,  20.0, 24.0,  2.8, 0),
		P( 1035.0,  1680.0,  20.0, 24.0,  0.0, F_ShortcutEnd),
		P(  936.6,  1680.0,  20.0, 24.0,  0.0, 0),
		P(  830.0,  1680.0,  20.0, 24.0,  0.0, F_BarrelRoll, 6.0, 0.0),
		P(  700.5,  1680.0,  20.0, 24.0,  0.0, 0),
		P(  574.5,  1680.0,  20.0, 24.0,  0.0, 0),
		P(  480.0,  1680.0,  20.0, 24.0,  1.4, 0),
		P(  396.8,  1671.3,  20.6, 24.0,  4.0, 0),
		P(  317.3,  1645.4,  22.0, 24.0,  1.4, 0),
		P(  237.8,  1619.6,  24.2, 24.0, -4.0, 0),
		P(  154.6,  1610.8,  27.0, 24.0, -1.4, 0),
		P(   27.0,  1610.8,  32.8, 24.0,  0.0, 0),
		P( -135.4,  1610.8,  38.0, 24.0,  0.0, 0),
		P( -275.4,  1610.8,  38.0, 24.0,  0.0, F_BigJump, 0.0, 55.0),
		P( -437.0,  1610.8,  37.0, 24.0,  0.0, 0),
		P( -595.4,  1610.8,  36.0, 24.0,  2.8, 0),
		P( -717.8,  1586.5,  36.1, 24.0,  8.0, 0),
		P( -821.7,  1517.1,  36.3, 24.0,  8.0, 0),
		P( -891.0,  1413.3,  36.6, 24.0,  8.0, 0),
		P( -915.4,  1290.8,  37.0, 24.0,  2.8, 0),
		P( -915.4,  1158.1,  37.6, 24.0,  0.0, 0),
		P( -915.4,  1025.3,  38.7, 24.0,  0.0, 0),
		P( -915.4,   894.5,  39.9, 24.0,  0.0, F_BarrelRoll, -6.0, 0.0),
		P( -915.4,   742.9,  41.4, 24.0,  0.0, 0),
		P( -915.4,   594.3,  42.7, 24.0,  0.0, 0),
		P( -915.4,   442.7,  43.7, 24.0,  0.0, 0),
		P( -915.4,   300.0,  44.0, 24.0,  2.8, 0),
		P( -892.6,   185.2,  43.7, 24.0,  8.0, 0),
		P( -827.5,    87.9,  42.8, 24.0,  8.0, 0),
		P( -730.2,    22.8,  41.6, 24.0,  8.0, 0),
		P( -615.4,     0.0,  40.0, 24.0,  2.8, 0),
		P( -430.8,     0.0,  30.7, 24.0,  0.0, 0),   // breakthrough billboard launch ramp (set piece, lat -6.5 m)
		P( -286.5,     0.0,  18.6, 24.0,  0.0, 0),
		P( -142.2,     0.0,   7.6, 24.0,  0.0, 0),
		};

		// Cliffside ledge shortcut: right fork, ~670 m vs 856 m of main road, but 12 m wide with 95 m radius
		// corners and a 7% drop at the end. Roughly 1-2 s faster if you nail it.
		FApexShortcutLayout S;
		S.BranchPoint = FindFlag(L.Points, F_ShortcutStart);
		S.RejoinPoint = FindFlag(L.Points, F_ShortcutEnd);
		S.Side = 1.f;
		S.Width = 1200.f;
		S.ParallelLength = 5000.f;
		S.Points = {
			P(1136.0, 1209.0, 30.5, 12.0, 4.0, 0),
			P(1171.0, 1243.0, 31.5, 12.0, 6.0, 0),
			P(1183.0, 1291.0, 33.5, 12.0, 0.0, 0),
			P(1183.0, 1360.0, 36.5, 12.0, 0.0, 0),
			P(1182.0, 1430.0, 39.5, 12.0, 0.0, F_BoostPad),
			P(1180.0, 1500.0, 39.0, 12.0, 0.0, 0),
			P(1178.0, 1569.0, 35.0, 12.0, 2.0, 0),
			P(1165.0, 1616.0, 30.0, 12.0, 6.0, 0),
			P(1130.0, 1651.0, 25.0, 12.0, 4.0, 0),
		};
		L.Shortcuts.Add(S);

		FApexTrackTheme& T = L.Theme;
		T.bNight = false;
		T.RoadColor = FLinearColor(0.145f, 0.15f, 0.15f);   // cool mid-grey asphalt: stays readable in the walls' shade
		T.WallColor = FLinearColor(0.26f, 0.19f, 0.14f);
		T.UndersideColor = FLinearColor(0.12f, 0.07f, 0.05f);
		T.BuildingColor = FLinearColor(0.2f, 0.1f, 0.06f);
		T.GroundColor = FLinearColor(0.42f, 0.24f, 0.12f);
		T.WaterColor = FLinearColor(0.01f, 0.03f, 0.05f);
		T.RockColor = FLinearColor(0.38f, 0.14f, 0.06f);
		T.GlowPrimary = FLinearColor(1.0f, 0.35f, 0.02f);
		T.GlowSecondary = FLinearColor(0.0f, 0.85f, 1.0f);
		T.GlowAccent = FLinearColor(1.0f, 0.05f, 0.4f);
		T.GlowStrength = 8.f;
		// Golden hour from the imported sunset dome (assets-src/environment/canyon/sky). The panorama's sun is painted at 5 deg;
		// the sky material stretches the horizon so it stands 12 deg up (apex_sky_materials.py), high enough for the light to
		// reach the road and flat ground between the walls. Light travels east-south-east (yaw 28, 28 deg off the long X
		// straights), so shadows rake across the road, the start straight and the climb to the rim have the sun on their faces,
		// and the west straight has it ahead to the right instead of dead centre.
		T.SunElevationDeg = 12.f;
		T.SunAzimuthDeg = 28.f;
		T.SunColor = FLinearColor(1.0f, 0.66f, 0.36f);
		T.SunIntensityLux = 42.f;
		T.SunSourceAngleDeg = 0.545f;
		T.SkyLuminanceFactor = FLinearColor::White;
		// The captured dome (strength 8) fills the shade: cool blue from the high sky (ZenithTint, apex_sky_materials.py)
		// against the warm key. Bright enough to read asphalt grain and car colours in the walls' shadow.
		T.SkyLightIntensity = 1.85f;
		T.SkyLightTint = FLinearColor(0.70f, 1.02f, 0.99f);   // keeps shaded asphalt grey, not mauve
		T.SkyLowerHemisphere = FLinearColor(0.8f, 0.42f, 0.28f);   // sunlit sand
		// Aerial perspective: the air between the lens and a far mesa is lit by the blue sky, so with distance rock loses its
		// saturation and contrast and turns blue-grey: a mesa 2 km off reads as 2 km off. Only towards the sun does the haze stay
		// warm. It starts 120 m out: the road the player is reading, and the next corner, keep their full contrast. No
		// volumetric fog (extinction 0) except in the groves: it laid a veil over the first 140 m.
		T.FogColor = FLinearColor(1.02f, 1.20f, 1.52f);
		T.FogDirectionalColor = FLinearColor(1.5f, 0.75f, 0.25f);
		T.FogDensity = 0.0068f;
		T.FogHeightFalloff = 0.08f;
		T.FogStartDistance = 12000.f;
		T.VolumetricFogExtinction = 0.f;
		T.bVolumetricClouds = true;     // only without the dome (apex.World.DaySkyDome 0), and only where r.VolumetricCloud allows
		T.ExposureEV100 = 2.5f;
		T.BloomIntensity = 0.45f;
		T.LensFlareIntensity = 0.15f;   // 0.8 put a yellow ghost blob on the road whenever the camera faced the low sun
		T.WhiteTemp = 6500.f;
		T.Saturation = 1.08f;
		return L;
	}
}

const TArray<FApexTrackLayout>& ApexTrackLayouts::GetAll()
{
	static const TArray<FApexTrackLayout> Layouts = { MakeNeonHarbor(), MakeSolarCanyon() };
	return Layouts;
}

const FApexTrackLayout* ApexTrackLayouts::Find(FName Id)
{
	for (const FApexTrackLayout& L : GetAll())
	{
		if (L.Id == Id)
		{
			return &L;
		}
	}
	return nullptr;
}

const FApexTrackLayout& ApexTrackLayouts::Get(FName Id)
{
	const FApexTrackLayout* L = Find(Id);
	return L ? *L : GetAll()[0];
}
