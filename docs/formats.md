| Implemented | Category | Format(s) | Description |  |
| --- | --- | --- | --- | --- |
| ✅ read: MLOD (P3DM, SP3X incl. the OFP default-path trailer), ODOL v7 (OFP/CWA), ODOL v28–75<br>❌ SP3D (headerless 2001 OFP demo models)<br>✅ write: MLOD P3DM and SP3X (loaded models byte-identical; models built in code with tagg builders, accepted by Binarize)<br>⚠️ write ODOL v28–75: header only (model info, skeleton, animations, face data written from fields; LOD bodies copied and moved; loaded models byte-identical); ODOL v7 not written | 3D Model | [P3D - MLOD](/wiki/P3D_File_Format_-_MLOD "P3D File Format - MLOD")<br>[P3D - ODOLv7](/wiki/P3D_File_Format_-_ODOLV7 "P3D File Format - ODOLV7")<br>[P3D - ODOLv4x](/wiki/P3D_File_Format_-_ODOLV4x "P3D File Format - ODOLV4x") | MLOD File Format<br>- uncompressed/unbinarised files<br>- editable<br>- there are two versions of MLOD model types, **SP3X** and **P3DM**: SP3X was primarily used in Operation Flashpoint when P3DM was used in later titles | ODOL File Format<br>- compressed/binarised versions of the MLOD model file<br>- not editable<br>- there are two versions of ODOL model types, ODOL v7 and ODOL v40: ODOL v7 are the equivalent of the MLOD's SP3X format for Operation Flashpoint, ODOL v40 of the P3DM format for later Arma titles<br>ⓘ<br>[ODOL Explorer](/wiki/ODOL_Explorer "ODOL Explorer") is able to read ODOL v7 and resave it back to SP3X MLOD format. |
| ✅ read (RTM_0100/0101 with RTM_MDAT, BMTR v3–5)<br>✅ write: RTM and BMTR (loaded files byte-identical), RTM → BMTR conversion as Binarize (translations exact, quaternions within 3/16384) | Animation | [RTM](/wiki/Rtm_\(Animation\)_File_Format "Rtm (Animation) File Format") |  |  |
| ✅ WSS read (PCM 8/16/24, 8- and 4-bit deltapacks)<br>✅ WSS write (byte-identical save; PCM and both deltapacks encoded byte for byte as WAVToWSS)<br>✅ OGG read (demux, Vorbis decode via stb_vorbis, external/stb_vorbis.c)<br>⚠️ floor-0 Vorbis (CWA voices): headers only<br>❌ OGG write (would need a Vorbis encoder; out of scope) | Audio | [WSS](/wiki/WSS_File_Format "WSS File Format")<br>OGG |  |  |
| ✅ metadata (Theora + Vorbis headers, frame count, duration)<br>❌ write (out of scope) | Video | [OGV](/wiki/OGV_File_Format "OGV File Format") |  |  |
| ✅ read (DXT1–5, ARGB4444/1555/8888, AI88, P8 .pac)<br>✅ write: byte-identical save; encode from RGBA to DXT1/3/5, ARGB4444/1555/8888, AI88 with ImageToPAA's layout (no P8, DXT2/4 or swizzle) | Texture | [PAA](/wiki/PAA_File_Format "PAA File Format")<br>PAC | Textures; needed by fonts. |  |
| ✅ read (OFP headerless, BIFo v1 and v2 with kerning)<br>✅ write (all three layouts; loaded fonts byte-identical) | Font | [FXY](/wiki/FXY_File_Format "FXY File Format") | Fonts are [PAA](/wiki/PAA_File_Format "PAA File Format") files containing the characters of the font. |  |
| ✅ read: OPRW v2/v3 (OFP), OPRW v12–25, 8WVR<br>✅ write: OPRW (all read versions; loaded terrains byte-identical, quad trees encoded as BI does), 8WVR<br>⚠️ read, write 4WVR, 1WVR, 9VBW (VBS), 0WZD (DayZ) from the wiki only (no sample files; Binarize no longer loads 4WVR); OPRW → 4WVR conversion (the CWA islands)<br>❌ PEW (no data) | Terrain | [PEW](/wiki/POSE_v60_File_Format "POSE v60 File Format")<br>OFP:<br>[WRP 4WVR](/wiki/Wrp_File_Format_-_4WVR "Wrp File Format - 4WVR")<br>[WRP OPRW](/wiki/Wrp_File_Format_-_OPRW2_%26_3 "Wrp File Format - OPRW2 & 3")<br>ArmA:<br>[WRP 8WVR](/wiki/Wrp_File_Format_-_8WVR "Wrp File Format - 8WVR")<br>[WRP OPRW](/wiki/Wrp_File_Format_-_OPRWv17_to_24 "Wrp File Format - OPRWv17 to 24") | PEW File Format<br>- uncompressed/unbinarised<br>- editable<br>- not usable by [Real Virtuality](/wiki/Real_Virtuality "Real Virtuality"), only used during the terrain design phase<br>- several versions of PEW files correspond to different releases of [Visitor](/wiki/Visitor_3 "Visitor 3") terrain editing tools along [Real Virtuality](/wiki/Real_Virtuality "Real Virtuality") evolutions<br>- all versions have a file character prefix in the first 4-bytes of the file of POSE and a character version in the next 3-bytes (eg. 'POSEW60') | WRP File Format<br>- compressed/binarised or uncompressed<br>- uncompressed comes in 4WVR and 8WVR format for use with OFP and ArmA respectively<br>- compressed/binarised has an OPRW file prefix in the first 4-bytes followed by a version number to indicate in which release of the [Real Virtuality](/wiki/Real_Virtuality "Real Virtuality") engine it it used<br>- not editable<br>- usable by [Real Virtuality](/wiki/Real_Virtuality "Real Virtuality") |
| ✅ PBO read, write (byte-identical save, pack), incl. the OFP: Elite checksum trailer<br>⚠️ EBO: properties only (encrypted) | Addon | [PBO](/wiki/PBO_File_Format "PBO File Format")<br>EBO | PBO File Format | EBO File Format<br>- **encrypted** |
| ✅ CPP (preprocessor), raP ArmA, raP OFP read<br>✅ raP Elite (signature after the magic) read and written, from the wiki only (no sample data)<br>✅ write: CPP text, raP ArmA and OFP (byte-identical rewrite; matches CfgConvert) | Config | [CPP](/wiki/CPP_File_Format "CPP File Format")<br>[BIN (OFP)](/wiki/raP_File_Format_-_OFP "raP File Format - OFP")<br>[BIN (OFP:E)](/wiki/raP_File_Format_-_Elite "raP File Format - Elite")<br>[BIN (ArmA)](/wiki/raP_File_Format_-_ArmA "raP File Format - ArmA") | CPP File Format | BIN File Format |
| ✅ read (text and raP)<br>✅ write (typed fields into the config, saved as text or raP) | Material | [RVMAT](/wiki/Rvmat_File_Format "Rvmat File Format") |  |  |
| ✅ read (text and raP)<br>✅ write (typed fields into the config, saved as text or raP)<br>⚠️ no real files to test against (the wiki examples only); the "spaces for zeros" raP quirk is not handled | Material | [Bimpas](/wiki/Bimpas_File_Format "Bimpas File Format") | Transition materials (Elite, Visitor 3): numbered passes, each an RVMAT and texture with an alpha per cell corner. |  |
| ✅ read (XML, CSV incl. legacy code pages)<br>✅ write (XML, CSV in UTF-8 or the original code pages) | Translation | [CSV](/wiki/Stringtable.csv "Stringtable.csv")<br>[XML](/wiki/Stringtable.xml "Stringtable.xml") |  |  |
| ✅ read<br>✅ write: byte-identical save; entries built from PAAs as `binarize -texheader` writes them (every entry of all 219 Arma 3 files rebuilt exactly; order not reproduced) | Texture index | [texHeaders.bin](/wiki/TexHeaders.bin_File_Format "texHeaders.bin File Format") | Per-addon index of texture sizes, formats and mipmaps, so the engine need not open each PAA. |  |
| ✅ read .bikey, .biprivatekey, .bisign (v2, v3); verify PBO signatures (all 507 Arma 3 PBO signatures; EBOs: the checksum signature only)<br>✅ write: byte-identical save; create keys (DSCreateKey), sign v2/v3 (byte-identical to DSSignFile, accepted by DSCheckSignatures); RSA on our own utils/bignum | Signing | [DSKeys](/wiki/DSKeys "DSKeys") | Server keys and addon signatures. |  |
| ✅ read, write (all 184274 files in CWA and Arma 3 byte-identical; WAVToLIP output too)<br>❌ generating lip sync from audio (WAVToLIP's own analysis) | Lip sync | [Lip](/wiki/Lip_File_Format "Lip File Format") | Mouth shapes over time for a speech sound. |  |
| ✅ read, write; validation of the wiki's rules (64-character fields, plain squad nick, .paa picture, numeric UIDs)<br>⚠️ no real files to test against (the wiki example only); parsed with yxml (external/yxml.c) | Multiplayer | [squad.xml](/wiki/squad.xml "squad.xml") | Squad details and members, hosted on the web. |  |

## Checked against the BI wiki

Every implemented format was compared with the wiki's "Real Virtuality File Formats" pages (copies in the
Odin repository's docs/wiki). Where the wiki and BI's own tools disagree, the tools win, and tests pin their behaviour:

- **PAA swizzle (TAGG SWIZ):** ImageToPAA decodes the opposite direction to the one the wiki describes; we follow
  ImageToPAA. Values with bit 3 set (e.g. 9 in _ADSHQ textures) mean "one".
- **WSS delta packs:** WAVToWSS wraps overflowing 8-bit sums and treats 0x80 as a plain delta. The wiki clamps,
  and it describes an "odd PCM length means 4-bit delta" rule that the tool does not use.
- **raP:** `array += {}` without `[]` (wiki usage example) is rejected by CfgConvert, and by us. Type 5 array
  flags: bit 0 means append, 2 means remove. Other values are kept as given. OFP files may omit the enum count.
- **Config integers:** values beyond 32/64 bits are converted the way CfgConvert converts them (the wiki is silent).
- **Stringtable CSV:** rows whose ID does not start with `STR` are comments. Unquoted fields are trimmed. A missing
  language falls back to the first column (OFP rule).
- **ODOL v7:** the "varying data after the mass" the wiki mentions is a packed mass array, which we decode. The
  edge tables are as the wiki says (per vertex, an index into the MLOD index table); all CWA models check out.
- **OPRW v24+ road links:** the u32 the wiki calls `Flags[4]` comes *after* the per-position bytes, not before.
  It is not an object id.
- **MLOD SP3X:** faces start with a 32-byte texture name (wiki "P3D Lod Faces"). Binarize accepts our SP3X output.
- **texHeaders.bin:** the layout is as the wiki has it. The first colour bytes are always 0, the second are the PAA's
  MAXC (BGRA). The average colour floats are AVGC × (1/255) in f32. The texture type comes from Binarize's suffix
  table: `_ti_ca` is thermal (not every `_ti`), and satellite tiles `s_NNN_NNN_lco` are colour, not linear.
- **DSKeys:** the layout is as the wiki has it (CryptoAPI key blobs). What a signature covers is not on the wiki.
  Checked against the shipped signatures and DSSignFile, it is three PKCS#1 v1.5 SHA-1 signatures:
  - the PBO's checksum;
  - SHA-1(checksum, name hash, prefix\);
  - SHA-1(file hash, name hash, prefix\).

  The name hash covers the sorted lowercase names of the files that have data. The file hash covers the files
  of chosen types: for v3 the scripts, .sqfc and configs; for v2 everything except media and binarised types.
  An EBO's checksum is its last 20 bytes, with no 0 byte before them.
- **8WVR:** the 10 terrains in BI's Arma 2 sample data read and save byte for byte. Chernarus has no trailing
  dummy object (the wiki says there is always one): its last object is followed by 12 zero bytes, which we keep.
- **Text configs:** CfgConvert drops 0 bytes wherever they are (some Arma 2 sample headers end with them), and
  skips control bytes before the first text of a line (a stray 0x01 ends some sample rvmats). We do the same.
- **WVR terrains:** 4WVR's elevation type is unclear on the wiki. We read both signed 16-bit units of 0.05 m
  and f32 metres, telling them apart by which layout puts readable names where the texture table and models
  should be. 1WVR has no object count: a 64-byte record is an object when it holds a .p3d name, else a net.
  Arma 3's Binarize does not load 4WVR (it writes an empty default world), so nothing checks these against BI.
- **Lip:** the first key need not be `0.000, 0` as the wiki says (WAVToLIP and CWA files start with other
  values). A few CWA files have only the `frame` line.

mod.cpp, meta.cpp, product.bin and resource.bin are plain configs (text or raP) that the config module reads
and writes. On the wiki but not implemented: PEW, SP3D.
