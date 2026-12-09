# Arma file formats in C

C99 readers and writers for the file formats of Arma 3 and of Operation Flashpoint / Arma: Cold War Assault, a
port of the Odin library of the same name. Windows only (Win32 for files, directories and random numbers),
built with MSVC. Third-party code is limited to a few small files in `external/`: stb_vorbis, stb_image and
stb_image_write (public domain), yxml (MIT, for squad.xml) and cargs (MIT, for the tools' options).

| Module        | Formats                               | Read                                                  | Write                                                                |
| ------------- | ------------------------------------- | ----------------------------------------------------- | -------------------------------------------------------------------- |
| `pbo`         | PBO, EBO                              | PBO (Arma and OFP), EBO properties                    | byte-identical save, pack from files                                 |
| `vfs`         | game paths over PBOs and loose folders | read, stat, list folders, walk                           | –                                                                 |
| `config`      | CPP/HPP/EXT/SQM text, raP (Arma, OFP) | preprocessor + parser, raP                            | text, raP (matches CfgConvert)                                       |
| `rvmat`       | RVMAT (text or raP)                   | typed stages and fields                               | text or raP                                                          |
| `bimpas`      | .bimpas (text or raP)                 | typed passes and corner alphas                        | text or raP                                                          |
| `stringtable` | stringtable.xml, stringtable.csv      | XML, CSV (with legacy code pages)                     | XML, CSV                                                             |
| `paa`         | PAA, PAC                              | DXT1–5, ARGB, AI88, P8                                | save, encode from RGBA                                               |
| `wss`         | WSS                                   | PCM, 8- and 4-bit deltapacks                          | save, encode (matches WAVToWSS)                                      |
| `ogg`         | OGG, OGV                              | Vorbis decode, Theora metadata                        | –                                                                    |
| `rtm`         | RTM, BMTR                             | both                                                  | both, RTM → BMTR                                                     |
| `fxy`         | FXY fonts                             | OFP, v1, v2                                           | all three                                                            |
| `p3d`         | MLOD, ODOL                            | MLOD, ODOL v7, ODOL v28–75                            | MLOD; ODOL header only                                               |
| `wrp`         | OPRW, 8WVR, 4WVR, 1WVR                | OPRW v2/v3, v12–25, 8WVR (and 9VBW, 0WZD), 4WVR, 1WVR | all of those; OPRW → 4WVR                                            |
| `texheaders`  | texHeaders.bin                        | all                                                   | byte-identical save, build from PAAs (matches Binarize)              |
| `lip`         | .lip lip-sync                         | all                                                   | byte-identical save (matches WAVToLIP's formatting)                  |
| `squadxml`    | squad.xml                             | squad and members                                     | with the wiki's header; `squadxml_validate` checks the wiki's limits |
| `dskeys`      | .bikey, .biprivatekey, .bisign        | all; verify signatures                                | save, create keys, sign (matches DSSignFile)                         |

Details, limits and the format notes are in [docs/formats.md](docs/formats.md). The results of reading and
writing every file of the game installs are in [docs/corpus-report.md](docs/corpus-report.md).

## Building

Needs Visual Studio's C compiler (`cl`); the scripts find it through `Scripts\run_vcvar.bat` when it is not on
the path. Everything is built with `/W4 /WX`.

```
Scripts\build.bat          builds build\arma.lib, the tests (build\test_*.exe), the tools and the examples
Scripts\build.bat debug    the same, unoptimised
Scripts\test.bat           builds, then runs every test executable
Scripts\test.bat paa       builds, then runs the PAA tests
```

The layout:

```
include/    the public headers: arma.h (every format), arma/<format>.h (one each), and in arma/utils/ the
            arena, string view and string map types the API uses
src/        the library sources, by module (src/arma/pbo/ ...), with their private headers; src/utils/ holds
            the internal helpers (files, SHA1, big numbers, UTF-8, the test framework ...)
external/   third-party code
tests/  tools/  examples/
```

Every `.c` file under `src` goes into `arma.lib`, so their names must be unique. To use the library, put
`include` on the include path, include `arma.h` (or one format's header, `arma/paa.h`), and link `arma.lib`,
plus `Shell32.lib` and `Advapi32.lib` (`bcrypt.lib` comes in by a `#pragma comment`).

## Usage

Memory comes from arenas (`Arena`, in `arma/utils/arena.h`): a zeroed `Arena` is ready to use, and `arena_free`
releases everything allocated from it. Functions return an `Arma_Error` (`ARMA_OK`, or `ARMA_ERR_BAD_MAGIC`,
`ARMA_ERR_UNEXPECTED_EOF`, `ARMA_ERR_INVALID_DATA`, `ARMA_ERR_UNSUPPORTED_VERSION` ...; `arma_error_name` gives
its name) and fill in an out parameter. Strings are `String_View`s, and they and many arrays borrow from the
input bytes, so keep those alive as long as the result.

```c
#include "arma.h"

Arena arena = {0};
Pbo p;
uint8_t* data;
size_t size;
TRY(pbo_open(&arena, "C:\\...\\Arma 3\\Addons\\signs_f.pbo", &p));
TRY(pbo_read_file(&p, SV("a3\\signs_f\\SignC\\data\\signc_01_co.paa"), &arena, &data, &size));

Paa texture;
uint8_t* rgba;
TRY(paa_load(&arena, data, size, false, &texture));
TRY(paa_decode(&texture, 0, false, &arena, &rgba)); // mip 0 as RGBA8

Config cfg;
TRY(cfg_load_file(&arena, "config.cpp", &cfg)); // preprocessed and parsed
Cfg_Rap_Options rap = {0};
uint8_t* bin;
size_t bin_size;
TRY(cfg_write_rap(&cfg, &rap, &arena, &bin, &bin_size)); // as config.bin
String_View text = cfg_to_text(&cfg, &arena);

pbo_close(&p);
arena_free(&arena);
```

Writers come in two kinds. `*_save`/`*_write*` writes a loaded or edited structure: a file loaded and written
back unchanged comes back byte for byte. Where a format is normally made by one of BI's tools, there are
constructors that match it: `paa_encode` (ImageToPAA's layout), `wss_encode` (WAVToWSS), `rtm_to_bmtr`
(Binarize), `cfg_write_rap` (CfgConvert), `texheaders_build_from_folder` (Binarize `-texheader`),
`dskeys_create_key` and `dskeys_sign` (DSCreateKey, DSSignFile), `p3d_make_*_tagg` (MLOD selections and
properties that Binarize accepts).

## Tools

- `afinfo <file>` or `afinfo <archive.pbo> [entry]` prints a summary of any supported file. `afinfo -x` extracts
  a PBO entry and `afinfo -png` decodes a texture to PNG.
- `corpus` reads (and writes back) every supported file in the game installs, including files inside PBOs,
  and reports per format. `corpus --formats=paa,wrp --out=report.md` limits the formats and writes a report.
  The Odin tool's single-dash spellings (`-formats=...`) work too.

## Examples

Small, commented programs in `examples/`, built with everything else into `build\`. The first two read Arma 3's
own addons, from the paths given on the command line.

- `pbo_config_p3d <archive.pbo> [config entry] [class]` opens a PBO, reads a config inside it, looks up a
  `CfgVehicles` class (values through its parents, with the class that defines each), then loads the class's
  model from the same PBO and lists its LODs, textures, materials and selections. Made for Arma 3's
  `Addons\soft_f.pbo`; the config and class default to `Offroad_01\config.bin` and `C_Offroad_01_F`.
- `vfs_model_textures <Arma 3 directory> [class]` mounts every addon in a `Vfs` and reads files by game path,
  whichever PBO they are in: the Offroad config, the archive of each model it names, one model's first LOD and
  the headers of the textures that LOD uses.
- `vfs_browse <Arma 3 directory> [folder]` uses the `Vfs` like a file system: lists a folder (each file with the
  PBO it is in), walks everything below it to total the files by extension, and reads a file.
- `make_addon [out.pbo]` needs no game data. It builds an addon from code: preprocesses and binarises a
  `config.cpp`, encodes a texture to PAA, packs both into a PBO with a prefix, then reads the PBO back and
  checks it.

## Tests and game data

Tests that build their input in code always run. Tests that need game files (and the corpus tool) look for
the installs at the paths in `tests/testdata.c` (not part of the library), which can be overridden with `ARMA3_DIR`,
`ARMA3_SAMPLES_DIR`, `ARMA3_TOOLS_DIR`, `ARMA_CWA_DIR` and `ARMA12_SAMPLES_DIR` (BI's Arma 1 and 2 sample data,
unpacked). Tests whose data is missing are skipped. Some tests compare against BI's tools from Arma 3 Tools
(CfgConvert, ImageToPAA, WAVToWSS, WAVToLIP, Binarize, DSSignFile) when they are installed.
