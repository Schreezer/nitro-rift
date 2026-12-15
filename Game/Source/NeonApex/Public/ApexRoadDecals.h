// NITRO RIFT — road detail on the track's road ribbon (world pass, environment_road_detail).
//
// Called once per track build by AApexTrack::BuildTrack, right after the scenery exists:
//  1. Ribbon: picks the T_Road_Ribbon* variant per road (night 4-lane = Neon curbs, night 2-lane = 2L amber centre line,
//     day 4-lane = Clean + worn procedural paint + dust, day 2-lane = 2L Clean + dust) and writes it into the track's
//     road MIDs (texture swaps on M_Apex_Road's UseRibbon branch). The main loop's tile length is fitted so the lap holds
//     a whole number of 40 m wet-mask tiles (no seam at the start line).
//  2. Decals: deterministic (seeded from the track id) mesh decals from decals.json's atlases, instanced one ISM per
//     mesh on the scenery actor: skid marks in braking zones, puddles (wet/night tracks), cracks / patches / oil,
//     manholes, curb drains along the gutter lines, trench drains at tunnel portals, arrows before forks and merges,
//     nitro chevrons before boost pads, a SLOW legend before the tightest corner, crosswalks on the harbor street.
// Everything is optional: without the environment_road_detail group (or with -ApexNoRoadDecals / apex.RoadDecals 0)
// the road keeps the master's defaults and no decal is placed.
#pragma once

#include "CoreMinimal.h"

class AApexTrack;
class AActor;
class UMaterialInstanceDynamic;

namespace ApexRoadDecals
{
	/** Owner: the actor that owns the decal components (the track's scenery, destroyed with it on rebuild). */
	NEONAPEX_API void Build(const AApexTrack& Track, AActor* Owner, UMaterialInstanceDynamic* MainRoadMID, UMaterialInstanceDynamic* ShortcutRoadMID);

	/**
	 * Along-road repeat of the ribbon (cm): one wet-mask tile = 4 ribbon BC tiles, ~40 m, fitted so the main loop holds a
	 * whole number of them. M_Apex_Road's ribbon, wet mask, detail normal and paint all repeat with it, so the road mesh may
	 * subtract any whole multiple of it from UV0.y without a visible seam. It must: procedural mesh UVs are 16-bit floats,
	 * and raw metres along a 5-7 km lap quantise to 2-4 m steps, which stretches the ribbon into streaks ("barcode") on
	 * every other 2 m segment. Rebase per mesh chunk: V = (Distance - floor(ChunkStart / Period) * Period) / 100.
	 */
	NEONAPEX_API float RibbonUVPeriodCm(const AApexTrack& Track, int32 RoadIndex);
}
