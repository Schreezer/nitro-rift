# Garage finishes

The order below runs from the weakest original presentation to the strongest. Each plate compares the
same default paint under fixed studio lighting at front three-quarter, side and rear three-quarter angles.
Left is the original and right is the revised car. These are CPU previews of the full-detail GLBs with
car.json materials and the game's local-space paint atlas. The preview approximates lighting and glass.
It omits Unreal's texture detail, distance fade, alternate dark-accent backing, speed effects,
post-processing and moving wheel materials.

| Car | What needed attention | Art direction | Source tris | Imported tris | Materials | Slots |
|---|---|---|---:|---:|---:|---:|
| [Hexrunner DR](hexrunner.jpg) | The hexagons vanish against lime paint | Graphite door blade behind the honeycomb, split vent stripes, steel spokes | 114,546 | 114,508 | 16 | 46 |
| [Ironclad Bastion](ironclad.jpg) | Flat grey door armour | Inset hazard bars, matching extractor guards and warm alloy rims | 112,556 | 112,544 | 17 | 46 |
| [Aurora GT](aurora.jpg) | Bright silver wheels compete with the body | Smoked bronze spokes, champagne sill sweep and a clearer view of the two-tone cabin | 111,658 | 111,640 | 17 | 46 |
| [Sparrow RS](sparrow.jpg) | The rally stripe leaves the rear half blank | Mountain stage motif, roof stripes and ivory gravel wheels | 112,024 | 111,986 | 16 | 46 |
| [Halcyon X](phantomx.jpg) | Heavy tint hides the cockpit, smooth wheel covers look empty | Copper spat and service-panel inlays, lighter tint and warm leather | 113,822 | 113,729 | 16 | 54 |
| [Bulldog V8](bulldog.jpg) | One plain side stripe and low contrast between rim and brake | Strobes above the pipes, satin alloy and oxblood cockpit | 113,844 | 113,832 | 16 | 46 |
| [Umbra LT](spectre.jpg) | Body and glass blend together while the gold wheels dominate | Warm inlays around the vents, softer gold and a visible three-seat cabin | 113,320 | 113,283 | 16 | 49 |
| [Kestrel Spyder](kestrel.jpg) | The broad cyan nose overwhelms the open cockpit | Forked stripe, darker mesh wheels and plum seats | 106,902 | 106,874 | 16 | 49 |
| [Vanta](vanta.jpg) | Turbine spokes disappear into the tyres | Brighter gunmetal, vent wedges and cyan quarter marks | 108,912 | 108,862 | 16 | 49 |
| [Nova Zero](novazero.jpg) | The aero wheels blend into the white body | Dark turbine faces and a small door timing mark above the original violet panels | 114,432 | 114,406 | 17 | 50 |

## Cost and integration

All numeric columns are the same before and after. Source triangles count the GLB index buffers.
Imported triangles and slots sum the existing Unreal static mesh registry tags on a parked LOD0 car
(one body, four wheels and four calipers, repeating Sparrow's front meshes on the rear axle).
Materials count distinct GLB slot names. Slots are per-component assignments, not measured draw calls.

Each car still uses three 2048² trim maps and two 1024² carbon maps. The fleet shares a 1024² flake normal
and the 2048 × 1024 linear RGBA8 panel atlas (8 MiB, no mipmaps). All ten masks share that atlas's alpha.
The RGB panel distances and directions are unchanged. The paint shader still samples the atlas once.
The new work is per-pixel arithmetic for the paint mix, contrast and distance fade. Frame time needs
measurement on the target hardware.

The game imports static FBXs from the separate art source repository (car pass `90d0296`).
Include the updated Spectre and
Vanta body assets with all four LODs in the next imported-art archive. Keep the current slot names and
exhaust and light sockets. The material assets and staged car data are tracked here.
The matching two-file overlay is `NitroRift-CarBodies.zip` (SHA-256
`dc232486199d02c20bb90169f71837c8ce1c9de1282da14f8114280b357b9fe8`).
Using only the old imported-art archive leaves the two seat fixes out.

## Verification

The two passenger buckets in Umbra moved 4 cm inward and 2.5 cm down. Vanta's two headrests moved
1.4 cm down. At LOD0 the minimum vertical clearance over the adjusted upper vertices was 13.3 mm
for Umbra and 9.7 mm for Vanta. The wheel geometry, material names, light locations and rig are unchanged.

Unreal 5.9 saved the graph and atlas and read back the changed parameters on 103 material instances.
The two reimported bodies retained four LODs, 13 material slots and six sockets each. The import
finished with zero errors and two warnings for nearly zero tangents and binormals on SM_Spectre_Body.
Vanta had similar display-level diagnostics. Both bodies retained the original LOD0 normal, UV and
polygon index arrays. Check both under moving lights in a rendered build. The headless import did not compile the shader or run a race.

To regenerate the atlas, run `python3 Game/SourceArt/CarGaps/bake_gaps.py` with NumPy and Pillow.
Refresh `apex_car_materials.py` in the editor after baking, then run
`python3 Game/SourceArt/CarGaps/test_coachwork.py` with Pillow to check the atlas, material plan and saved assets.

## Possible campaign rewards

Three existing variants highlight different features without new meshes or textures.
**Night Stage** puts amber against Sparrow's dark body, **Drift White** brings out Hexrunner's magenta
graphics, and **Night Shift** flips Nova Zero's accent to magenta. Unlock rules and prices are outside
this art pass. No new parts, fonts or third-party imagery were used.
