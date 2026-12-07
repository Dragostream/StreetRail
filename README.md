# Street Rail

Source of **Street Rail**, an original Satisfactory mod that adds flexible **railway viaducts** carrying the **game's own train tracks**: single or double track, light or dark concrete, laid in four clicks with piers that reach down to the ground, plus **prefab junctions** with the game's switches and signals already placed.

- Game: Satisfactory 1.2.5.2 (CL 523335) or later
- Requires: Satisfactory Mod Loader (SML) 3.12.1 or later
- Install: through Satisfactory Mod Manager / [ficsit.app](https://ficsit.app/mod/StreetRail)

![Single track viaduct with a train](images/streetrail-viaduct.jpg)

## Pieces

The **Street Rail** milestone is set for HUB tier 2 (100 Concrete). Once it is unlocked, open the Build Gun and pick **Street Rail** in the left column.

**Rail Viaducts**: four spline viaducts, **Single Track** (12 m deck) and **Double Track** (20 m deck, tracks 9 m apart), each in **Light** or **Dark** concrete. Placement takes four clicks: click the start on the ground, rocks, a foundation or the free end of a viaduct or junction of the same width; raise it by moving your aim up (up to 300 m) and click; click the end; raise it the same way and click to build. On viaduct and junction ends the height is already given and that step is skipped. Aiming at an end, at the rails or signals on it, or past a raised end snaps the new piece to it. Up to 1 km between the ends, grades up to 28 %, curve radius from 24 m.

- The tracks on the deck are **vanilla railroad tracks**, joined to the next viaduct, junction or free track end: trains, stations and signals work as usual.
- Double track runs on the right, one way per track, with **block signals** along the viaduct (their cost is added).
- Box girder deeper over the piers; Y piers above 16 m and columns below, down to the ground (up to 600 m); glass parapets, LED strips and the game's own **street lights**, lit only at night.
- Cost every 16 m: Single Track 6 Concrete, 2 Steel Beams, 2 Steel Pipes; Double Track 10 Concrete, 4 Steel Beams, 4 Steel Pipes.

**Rail Junctions**: twenty prefabs, **Y Left**, **Y Right**, **T**, **Diamond** crossing and **4-Way**, single or double track, light or dark. Aim at the free end of a viaduct of the same width and the junction snaps on (scroll to choose which arm attaches); elsewhere it sits on the ground and the wheel turns it. The vanilla tracks, switches, switch levers and signals come with it: a **path signal** on every track going in and a **block signal** on every track coming out.

![Double track viaduct, dark concrete](images/streetrail-double.jpg)

## Building

1. Set up the [SML v3.12.1 Starter Project](https://github.com/satisfactorymodding/SatisfactoryModLoader/tree/v3.12.1) with [Unreal Engine CSS 5.6.1 and Wwise](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/dependencies.html).
2. Put the `StreetRail` folder into the Starter Project's `Mods` folder, so that `Mods/StreetRail/StreetRail.uplugin` exists. Build the `FactoryEditor` target in `Win64 Development`.
3. Run `Tools/import_into_unreal.py` with Python in the CSS editor opened on the Starter Project (**Tools → Execute Python Script**), or headless with `UnrealEditor-Cmd -ExecutePythonScript`. The script creates materials, meshes, Blueprints, recipes and the milestone.
4. Package with [Alpakit](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/project_setup.html) for the Windows and WindowsServer targets.

To change geometry, run `Tools/export_meshes.py` in Blender 5.2 (`blender --background --python Tools/export_meshes.py`): it writes the FBX meshes, textures, `Pieces.json` and `Junctions.json`. Junction layouts (tracks, switches, signals, piers, lamps) come from `Tools/junctions.py` (pure Python); the icons are drawn by `Tools/make_icons.py` (Python 3 with Pillow).

## Layout

| Path | Content |
|---|---|
| `StreetRail.uplugin` | Plugin manifest |
| `Source/StreetRail` | C++ module: viaduct and junction buildables and holograms, vanilla tracks, switches and signals, piers, lamps, snapping |
| `Art` | FBX meshes, icons, textures, `Pieces.json` and `Junctions.json` |
| `Tools/export_meshes.py` | Blender 5.2 script: meshes, textures and metadata |
| `Tools/junctions.py` | Junction geometry: tracks, signals, piers and lamps |
| `Tools/make_icons.py` | Python + Pillow script that draws the icons |
| `Tools/import_into_unreal.py` | Unreal editor script that builds materials, meshes, Blueprints, recipes and the milestone |
| `images` | Renders for the mod page, made in Blender with the mod's own meshes and the game's railway, trains and street light |

Street Rail shares its design and part of its code with Street 32 and Street 16 by the same author, with its own class names so the mods can be installed together. The code, build scripts and texts were written with the help of AI coding assistants, under the author's direction and testing in game.
