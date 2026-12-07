# Corpus report

Every supported file in the Arma 3, Arma 3 Samples, Arma 3 Tools and Arma: Cold War Assault installs, and in
BI's Arma 1 and 2 sample data (unpacked), loose or inside PBOs, read by the C build's `corpus --verify-hash` (2026-12-07, 11 minutes).
Where a format has a writer, the file is also written back and must come out byte for byte (WRP and ODOL are
also re-encoded or moved and read again).

The failures are all in the data:
- config-text: 3 Arma 3 mission description.ext files, and 7 Arma 2 sample configs, `#include` files that are
  not shipped (the samples lack `\ca\speechVariants.hpp`).
- rtm: one Arma 2 sample animation is an empty file.
- rvmat: one Arma 2 sample material is corrupt (a 0x01 byte first, `};e` last). CfgConvert rejects it too.

Includes in the Arma 1 and 2 samples resolve through their `CA`, `RootCfg` and `ASM_Data_*` folders mounted
as `\ca` (Arma 1 and 2 separately).

The totals, versions and failures are the same as the Odin library's report. Only the example paths listed
under a failure can differ, because the directory walks visit folders in a different order.

| Format | Total | OK | Failed |
| --- | ---: | ---: | ---: |
| bikey | 12 | 12 | 0 |
| bisign | 732 | 732 | 0 |
| bisurf | 139 | 139 | 0 |
| config-bin | 1499 | 1499 | 0 |
| config-text | 1288 | 1278 | 10 |
| fxy | 553 | 553 | 0 |
| lip | 184274 | 184274 | 0 |
| model-cfg | 400 | 400 | 0 |
| ogg | 191664 | 191664 | 0 |
| p3d | 20971 | 20971 | 0 |
| paa | 57834 | 57834 | 0 |
| pbo | 951 | 951 | 0 |
| pbo-entry | 1784 | 1784 | 0 |
| rtm | 10830 | 10829 | 1 |
| rvmat | 47635 | 47634 | 1 |
| sqm | 860 | 860 | 0 |
| stringtable | 530 | 530 | 0 |
| texheaders | 219 | 219 | 0 |
| wrp | 29 | 29 | 0 |
| wss | 27691 | 27691 | 0 |

### bikey
Versions: `1024bit`: 12,

### bisign
Versions: `v3`: 732,

### bisurf
Versions: `text`: 139,

### config-bin
Versions: `rap`: 1441, `rap-ofp`: 58,

### config-text
Versions: `text`: 1278,
- **Not_Found** × 10
  - `F:\SteamLibrary\steamapps\common\Arma 3\Expansion\Addons\missions_f_oldman.pbo::Missions\REPRO_objectSimulationLoadGame.Tanoa\description.ext`
  - `D:\SteamLibrary\steamapps\common\Arma 3 Samples\Scenario_Design\Example_EndGame\MP_EndGame01.VR\description.ext`
  - `D:\SteamLibrary\steamapps\common\Arma 3 Samples\Scenario_Design\Example_Supports\MP_GroundSupport01.Altis\description.ext`
  - `E:\ArmaWork\Arma 1 & 2 Samples\A2SM_Data_DPL_APL\Creatures\CA\Characters2\config.cpp`
  - `E:\ArmaWork\Arma 1 & 2 Samples\A2SM_Data_DPL_APL\Creatures\CA\Characters_ACR\config.cpp`

### fxy
Versions: `OFP`: 45, `V1`: 208, `V2`: 300,

### lip
Versions: `frame`: 184274,

### model-cfg
Versions: `text`: 400,

### ogg
Versions: `Skeleton+Theora YUV420`: 17, `Skeleton+Theora YUV420+Vorbis 2ch`: 43, `Theora YUV420`: 5, `Theora YUV420+Vorbis 2ch`: 71, `Vorbis 1ch`: 184459, `Vorbis 1ch (floor 0, not decoded)`: 5809, `Vorbis 2ch`: 1194, `Vorbis 2ch (floor 0, not decoded)`: 66,

### p3d
Versions: `MLOD`: 7705, `ODOL v7`: 2794, `ODOL v73`: 10472,

### paa
Versions: `AI88`: 1605, `ARGB1555`: 2, `ARGB4444`: 2012, `ARGB8888`: 1, `DXT1`: 24350, `DXT1 swizzled`: 7192, `DXT5`: 16973, `DXT5 swizzled`: 5507, `P8 (no type) lzss-marker`: 192,

### pbo
Versions: `ebo (encrypted)`: 225, `pbo`: 512, `pbo (no hash)`: 214,

### pbo-entry

### rtm
Versions: `BMTR v5`: 5831, `RTM_0101`: 4998,
- **Bad_Magic** × 1
  - `E:\ArmaWork\Arma 1 & 2 Samples\A2SM_Anims_DPL_APL_part2\A2SM_Anims_APL_part2\CA\Anims\Characters\data\Anim\sdr\cts\IDLING\AmovPercMstpSnonWnonDnon_idleInitLoop.rtm`

### rvmat
Versions: `rap`: 38137, `text`: 9497,
- **Invalid_Data** × 1
  - `E:\ArmaWork\Arma 1 & 2 Samples\A2SM_Data_ADPL-SA_APL-SA\Structures\CA\Structures\Furniture\Chairs\ch_mod_h\Data\ch_mod_h_fab_DT.rvmat`

### sqm
Versions: `rap`: 235, `rap-ofp`: 169, `text`: 456,

### stringtable
Versions: `csv`: 238, `csv (legacy)`: 238, `xml`: 54,

### texheaders
Versions: `v1`: 219,

### wrp
Versions: `8WVR`: 10, `OPRW v2`: 8, `OPRW v24`: 3, `OPRW v25`: 6, `OPRW v3`: 2,

### wss
Versions: `Delta8 1ch`: 18701, `Delta8 2ch`: 8498, `PCM16 1ch`: 465, `PCM16 2ch`: 21, `PCM24 1ch`: 1, `PCM24 2ch`: 1, `PCM8 1ch`: 4,
