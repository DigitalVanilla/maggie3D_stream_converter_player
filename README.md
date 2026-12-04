# Maggie Stream Converter

Small terminal converter for `.obj` morph frames into the `.mpt` stream format
used by `SpyMaggieStreamLoad`.

## Version 1.1.1 — 2026-12-04

- Added bending-ribbon and waving-flag samples, each with 50 OBJ frames and an MPT.
- Textureless MPTs use the selected generated fallback without inheriting an old DDS.
- Selecting a fallback pattern can override an embedded texture for preview; uncheck
  **Use generated texture** to restore the loaded texture without changing the file.
- Added MPT preview regression checks and a reproducible sample-generation script.

The MPT file format and minimum player version remain 1.0.0.

## Version 1.1.0 — 2026-12-03

- Twelve procedural fallback patterns shared by GUI preview and DXT1 MPT output.
- Saved fallback-pattern selection and accurate texture descriptions.
- Fixed UV Test Grid palette bounds and stripe spacing across texture sizes.
- Fixed fallback handling for incomplete DDS mip chains.
- Repaired the sphere-wave sample's UV seams and poles across all 50 OBJ frames.
- Updated default SDK paths to `Y:/SDK` and added `make test` texture regression checks.

The MPT file format and minimum player version remain 1.0.0.

## Demo Scene Production

This tool was used to create the `Spy Girl` demo by Oranges for Deadline 2026.
The public source code for that demo is available at
[DigitalVanilla/oranges_spy_girl](https://github.com/DigitalVanilla/oranges_spy_girl.git).

## Screenshots

<p align="center">
  <img src="screenshots/screenshot_gui_0.png" alt="Maggie Stream Converter GUI preview" width="49%">
  <img src="screenshots/screenshot_gui_1.png" alt="Maggie Stream Converter GUI texture and conversion controls" width="49%">
</p>

## MPT File Format

MPT files written by this converter use a compact binary stream. All numeric
fields are stored in big-endian byte order, including `float32` values. Do not
read the header directly as a native C struct on little-endian machines unless
you swap each numeric field.

Current files start with this 52-byte versioned header:

```c
typedef struct MptHeaderDisk
{
    char magic[4];                    /* "MRPH" */
    uint32_t format_version_be;       /* 0x00010000 = 1.0.0 */
    uint32_t min_player_version_be;   /* oldest compatible player */
    uint32_t ticks_per_frame_be;      /* animation ticks at 50 Hz */
    uint32_t frame_count_be;
    uint32_t vertex_count_be;
    uint32_t index_count_be;
    float bounds_size_be[3];          /* x, y, z */
    float bounds_min_be[3];           /* x, y, z */
} MptHeaderDisk;
```

Version longs are encoded as `major << 16 | minor << 8 | patch`, so version
`1.0.0` is `0x00010000`. A player should accept a file when
`min_player_version <= player_version`.

Header offsets:

```text
0x00  char[4]   magic, "MRPH"
0x04  u32be     format_version
0x08  u32be     min_player_version
0x0c  u32be     ticks_per_frame
0x10  u32be     frame_count
0x14  u32be     vertex_count
0x18  u32be     index_count
0x1c  f32be[3]  bounds_size
0x28  f32be[3]  bounds_min
0x34            end of current header
```

After the header, the stream layout is:

```text
vertex_count base vertices:
  f32be x, y, z
  f32be u, v

index_count indices:
  u16be index

frame_count animation frames:
  vertex_count position deltas:
    f32be dx, dy, dz
  vertex_count normals:
    s8 nx, ny, nz     /* normalized -127..127 */

texture section:
  u32be width
  u32be height
  u32be format        /* 4 = DXT1 */
  DXT1 mip data       /* top level down to 32x32 */
```

The base vertex positions are from frame 0. Each animation frame stores
position deltas relative to that base mesh, followed by packed signed-byte
normals for the same vertex order. Indices are unsigned 16-bit values, so the
maximum expanded vertex index is `65535`.

## Build

```sh
make all
```

The executable is written to:

```text
build/maggie-stream-converter.exe
```

## Usage

```sh
build/maggie-stream-converter.exe <obj-frame-dir-or-pattern> [output.mpt]
```

Options:

```text
-o, --output <file>          Output .mpt path
-t, --texture <file.dds>     Optional square DXT1 DDS texture
-s, --texture-size <value>   Width or Maggie exponent, e.g. 512 or 9
-f, --time-per-frame <ticks> Animation 50 Hz ticks per frame, default 2
-n, --max-frames <count>     Convert at most this many sorted OBJ frames
-q, --quiet                  Print only errors; hide progress and summary
-h, --help                   Show converter help
--version                    Show converter version
--interactive                Prompt for values in the terminal
```

The converter infers texture size from a supplied DDS header. Use
`--texture-size` only when you want to force a specific width/check, or when no
DDS is supplied and you want a generated checker fallback texture at a size other
than the default `512x512`.

OBJ material files are not parsed. Texture input is explicit through
`--texture`; without it, the converter embeds a black/white checker fallback
texture with 16x16 pixel squares.

While converting, the terminal shows a 10-slot progress bar where each `=` is
10%. Use `--quiet` to suppress the progress bar and summary output.

Accepted texture sizes are square powers of two from `32x32` through
`1024x1024`, matching the MeshView_Morph loader's mip-size range. Top-level-only
DDS files are accepted; missing stream mip levels are filled with checker DXT1
fallback data.

MPT vertex indices are stored as unsigned 16-bit values, so the converter
rejects OBJ sequences that expand beyond `65535` unique position/UV vertices.
If your runtime still uses MeshView_Morph's original fixed 4096-position upload
buffer, raise that runtime buffer too before loading larger streams.

The first argument can be either a folder or a filename pattern. In both cases,
matching `.obj` files are sorted by filename before conversion:

```sh
build/maggie-stream-converter.exe dance/dancer* dance/dancer.mpt
build/maggie-stream-converter.exe dance/dancer_*.obj dance/dancer.mpt
```

Wildcards are supported in the filename only, not in folder names. If your shell
expands `*` before launching the program, quote the pattern.

Use `--max-frames` when the folder or pattern matches more frames than you want:

```sh
build/maggie-stream-converter.exe dance/dancer_*.obj dance/dancer.mpt --max-frames 832
```

The progress bar uses the limited frame count when this option is supplied, so
frame `832/832` is `100%` even if the pattern matched more files.

## FBX Baking Helper

Animated `.fbx` files can be baked to an OBJ sequence with Blender in background
mode. This is useful for skinned or keyframed meshes before converting to MPT:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --prefix dancer_ --start 1 --end 832
```

Then convert the baked sequence:

```sh
build/maggie-stream-converter.exe "dance_objs/dancer_*.obj" dance.mpt
```

The bake script snapshots faces and UVs from the first baked frame, then writes
each later frame with that same layout and only changes evaluated vertex
positions. This matches the MPT converter, which reads faces/UVs from frame 1
and positions from the rest of the sequence. Use `--objects Body,Hair*` to bake
only specific mesh objects, or `--list-objects` to print imported mesh names.

Blender command shape:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- [bake options]
```

The `--` separator is important: Blender reads everything before it, and the
bake script reads everything after it.

FBX bake options:

```text
--fbx <file.fbx>             Input FBX file; required
--out <folder>               Output folder for baked OBJ frames; required unless using --list-objects or --scene-info
--prefix <text>              Output filename prefix; default is the FBX stem plus underscore
--start <frame>              First Blender frame to bake; default is imported scene start
--end <frame>                Last Blender frame to bake; default is imported scene end
--step <count>               Bake every Nth frame; default 1
--zero-pad <digits>          Frame number zero padding; default 4, e.g. 0001
--objects <names/patterns>   Comma-separated mesh object names or wildcards, e.g. Body,Hair*
--scale <value>              Multiply exported vertex positions; default 1.0
--forward-axis <axis>        OBJ forward axis, Blender-style; default -Z
--up-axis <axis>             OBJ up axis, Blender-style; default Y
--list-objects               Import the FBX, print mesh object names, then exit
--scene-info                 Import the FBX, print scene frame range and mesh names, then exit
--no-topology-check          Skip diagnostic topology comparisons; the writer still requires matching vertex counts
--strict-topology-check      Also require triangle and UV loop layout to stay unchanged
--verbose                    Print selected objects and written frame paths
-h, --help                   Show bake script help
```

Axis choices are `X`, `Y`, `Z`, `-X`, `-Y`, and `-Z`, matching Blender's OBJ
exporter. Forward and up cannot use the same base axis.

### About `--objects`

`--objects` selects which mesh objects inside the FBX are baked. These are
Blender object names from the imported FBX, not file names. If you omit
`--objects`, every mesh object in the FBX is baked into each OBJ frame.

First, list the mesh names in the FBX:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --list-objects
```

Example output might be:

```text
Mesh objects:
  Body
  Hair
  Eyes
  Shoes
  Weapon
```

To bake only the body:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --objects Body
```

To bake body and hair together into one OBJ per frame:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --objects Body,Hair
```

Wildcards are allowed. `Hair*` means every mesh object whose name starts with
`Hair`, such as `Hair`, `Hair_Long`, or `Hair_Cards`:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --objects Body,Hair*
```

This is useful when the FBX contains helper meshes, weapons, hidden parts, or
separate accessories that you do not want in the final MPT. The selected objects
are combined into the exported OBJ frame sequence, but their vertex counts/order
must stay stable across all frames.

By default the bake script checks mesh names and vertex counts, because the MPT
converter uses faces and UVs from the first OBJ frame and reads only vertex
positions from later frames. Use `--strict-topology-check` when you want to
diagnose whether Blender's evaluated triangle or UV loop layout is changing
inside the FBX, even though the written OBJ sequence is locked to frame 1.

Examples:

```sh
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --list-objects
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --prefix dancer_ --start 1 --end 832 --scale 0.1 --forward-axis=-Z --up-axis=Y
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --objects Body,Hair* --step 2
blender -b --python tools/bake_fbx_to_obj_sequence.py -- --fbx dance.fbx --out dance_objs --strict-topology-check
```

## Smoke Test

```sh
build/maggie-stream-converter.exe samples/waving_flag build/waving_flag.mpt
```

## Animated Samples

| Folder | Animation | Frames | Vertices | Triangles |
| --- | --- | ---: | ---: | ---: |
| `samples/bending_ribbon` | A ribbon bending and twisting along its length | 50 | 441 | 768 |
| `samples/waving_flag` | A waving flag with its left edge fixed | 50 | 693 | 1280 |

Each folder contains numbered OBJ frames and an MPT named after the folder,
with a 512x512 checker texture. Both animations loop over two seconds at
25 fps (2 ticks per frame). Vertex order, triangle layout, and UVs stay constant
throughout each sequence; the UVs cover the full 0–1 square.

Open the MPT in the GUI for immediate playback. To try the procedural patterns,
select the sample folder with **Folder...**, click **Scan Frames**, and choose a
**Fallback pattern**. These are single-surface meshes; leave back-face culling
off to see them from either side.

To regenerate these sample files after building the CLI:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/generate_animated_samples.ps1 -Force
```

The generator checks loop closure, fixed flag anchors, and triangle areas before
exporting. `-Force` permits replacing the generated OBJ and MPT files in these two
folders; without it, existing folders are left untouched.

## GUI

The SDL3/OpenGL/ImGui GUI is a separate target so the terminal converter stays clean:

```sh
make gui
```

The GUI executable is written to:

```text
build/maggie-stream-gui.exe
```

By default the Makefile looks for ImGui and SDL3 here:

```text
Y:/SDK/imgui
Y:/SDK/SDL3
```

Override `IMGUI_DIR` or `SDL3_DIR` on the make command line if your local SDK paths change. The GUI can scan OBJ folders or filename patterns, preview the selected OBJ frame with flat/Gouraud shading, twelve procedural fallback patterns, wireframe, X-ray wire, and back-face culling toggles, and run conversion through the shared core API. After opening an MPT for inspection, `Patch .DDS` replaces only its embedded texture section with the selected DXT1 DDS and preserves all geometry and animation data.

The fallback selector includes Checkerboard, UV Test Grid, Grid, Stripes, Dots,
Color Bars, UV Coordinates (red = U, green = V), Labeled Checker (A1–D4),
Concentric Rings, Diagonal Checker, Brick Tiles, and Marble. The selected pattern
is shared by the preview and exported DXT1 texture. Brick Tiles and Marble repeat
across texture edges; the marble is deterministic so it stays stable during animation.

The GUI stores convenience settings such as Blender path, FBX bake fields, and the selected fallback pattern in `maggie-stream-gui.pref` in the project root.

Opening an MPT uses its embedded texture when available, or the selected fallback
pattern when it has none. Choosing a **Fallback pattern** switches to that generated
texture immediately, including when an MPT contains an embedded checker. Uncheck
**Use generated texture** to restore the loaded texture. This is a preview override;
it does not modify the MPT on disk. Loading a DDS selects that DDS for preview.

`make test-preview` checks MPT loading and texture selection, including textureless
files, generated overrides, and restoring embedded textures. It needs the GUI SDK
headers but does not open a window.

Run the texture regression checks with `make test`. They cover all twelve patterns
at 32–1024 pixels, stripe spacing, UV palette bounds, and complete or truncated
DDS mip chains. The tests remove their temporary DDS fixture after running.

## Release Package

Build both executables and copy the runtime files into `release/`:

```sh
make release
```

For a fresh package that removes `build/` first and then rebuilds everything:

```sh
make rebuild-release
```

The release folder contains:

```text
maggie-stream-converter.exe
maggie-stream-gui.exe
SDL3.dll
README.md
tools/bake_fbx_to_obj_sequence.py
samples/
```

Use `RELEASE_DIR` to write the package somewhere else inside this checkout:

```sh
make release RELEASE_DIR=release-test
```

To force a fresh 1.1.1 build while keeping earlier release packages, use:

```sh
make -B release RELEASE_DIR=release/1.1.1
```
