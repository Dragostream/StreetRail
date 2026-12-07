"""Generate the cooked-build inputs of Street Rail in the SML starter project using Unreal Python."""

import json
import math
from pathlib import Path

import unreal


ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "Art"
MOUNT = "/StreetRail"
PREFIX = "StreetRail"
ASSETS = unreal.EditorAssetLibrary
BLUEPRINTS = unreal.BlueprintEditorLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
NODES = unreal.MaterialEditingLibrary


def required(value, message):
    if value is None or value is False:
        raise RuntimeError(message)
    return value


def set_props(obj, **properties):
    for prop, value in properties.items():
        try:
            obj.set_editor_property(prop, value)
        except Exception as original:
            # Le proprietà native di FactoryGame possono avere il nome originale (mDisplayName...).
            if not prop.startswith("m_") or "Failed to find property" not in str(original):
                raise
            native_name = "m" + "".join(word[:1].upper() + word[1:] for word in prop[2:].split("_"))
            try:
                obj.set_editor_property(native_name, value)
            except Exception:
                raise original


def get_blueprint(path, parent):
    asset = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else (
        BLUEPRINTS.create_blueprint_asset_with_parent(path, parent)
    )
    required(asset, f"Blueprint non creato: {path}")
    cls = required(BLUEPRINTS.generated_class(asset), f"Classe assente: {path}")
    return asset, cls, unreal.get_default_object(cls)


def write_blueprint(path, parent, **values):
    asset, cls, defaults = get_blueprint(path, parent)
    set_props(defaults, **values)
    required(ASSETS.save_loaded_asset(asset, only_if_is_dirty=False), f"Salvataggio fallito: {path}")
    return cls


def import_file(filename, folder, options=None, refresh=False):
    """Importa un file; se l'asset esiste lo riusa, oppure lo sovrascrive con refresh=True."""
    path = f"{folder}/{filename.stem}"
    if ASSETS.does_asset_exist(path) and not refresh:
        return required(ASSETS.load_asset(path), f"Risorsa non caricata: {path}")
    task = unreal.AssetImportTask()
    set_props(task, filename=str(filename), destination_path=folder, replace_existing=True,
              destination_name=filename.stem, automated=True, save=True)
    if options:
        set_props(task, factory=unreal.FbxFactory(), options=options)
    TOOLS.import_asset_tasks([task])
    return required(ASSETS.load_asset(path), f"Importazione fallita: {filename.name}")


# --------------------------------------------------------------------------------------------- materiali

def new_material(name):
    """Materiale ricreato da zero a ogni import, così segue sempre questo script."""
    folder = f"{MOUNT}/Materials"
    path = f"{folder}/M_{PREFIX}_{name}"
    if ASSETS.does_asset_exist(path):
        material = required(ASSETS.load_asset(path), path)
        NODES.delete_all_material_expressions(material)
    else:
        material = required(TOOLS.create_asset(f"M_{PREFIX}_{name}", folder, unreal.Material,
                                              unreal.MaterialFactoryNew()), path)
    material.set_editor_property("used_with_spline_meshes", True)
    material.set_editor_property("used_with_static_lighting", False)
    return material, path


def constant(material, value, x, y):
    if isinstance(value, (int, float)):
        node = NODES.create_material_expression(material, unreal.MaterialExpressionConstant, x, y)
        node.set_editor_property("r", float(value))
    else:
        node = NODES.create_material_expression(material, unreal.MaterialExpressionConstant3Vector, x, y)
        node.set_editor_property("constant", unreal.LinearColor(*value, 1.0))
    return node


def connect(material, node, prop, output=""):
    required(NODES.connect_material_property(node, output, prop), f"{material.get_name()}: collegamento {prop}")


def finish(material, path):
    NODES.recompile_material(material)
    required(ASSETS.save_loaded_asset(material, only_if_is_dirty=False), path)
    return material


def make_solid(name, color, roughness, metallic=0.0, specular=None):
    material, path = new_material(name)
    connect(material, constant(material, color, -420, -120), unreal.MaterialProperty.MP_BASE_COLOR)
    connect(material, constant(material, roughness, -420, 120), unreal.MaterialProperty.MP_ROUGHNESS)
    if metallic:
        connect(material, constant(material, metallic, -420, 40), unreal.MaterialProperty.MP_METALLIC)
    if specular is not None:
        connect(material, constant(material, specular, -420, 200), unreal.MaterialProperty.MP_SPECULAR)
    return finish(material, path)


def world_aligned(material, function_name, texture, size, x, y):
    """Chiamata a una funzione WorldAligned* del motore; None se la funzione o i collegamenti mancano."""
    function = unreal.load_asset(f"/Engine/Functions/Engine_MaterialFunctions01/Texturing/{function_name}")
    if not function:
        return None
    call = NODES.create_material_expression(material, unreal.MaterialExpressionMaterialFunctionCall, x, y)
    call.set_editor_property("material_function", function)
    source = NODES.create_material_expression(material, unreal.MaterialExpressionTextureObject, x - 400, y - 40)
    source.set_editor_property("texture", texture)
    width = constant(material, (size, size, size), x - 400, y + 120)
    if (NODES.connect_material_expressions(source, "", call, "TextureObject") and
            NODES.connect_material_expressions(width, "", call, "TextureSize")):
        return call
    return None


def make_concrete(name, texture, normal, macro, roughness, tint):
    """Calcestruzzo con texture allineate al mondo (4 m per ripetizione), perché piloni e cassone vengono scalati
    molto e le UV della mesh si stirerebbero: colore 2048 px, normal map con grana e bolle d'aria, e una variazione
    larga (23 m) che spezza la ripetizione."""
    material, path = new_material(name)
    color = world_aligned(material, "WorldAlignedTexture", texture, 400.0, -700, -200)
    if color is None:
        unreal.log_warning(f"Street Rail: WorldAlignedTexture non disponibile per {name}, uso le UV della mesh.")
        NODES.delete_all_material_expressions(material)
        sample = NODES.create_material_expression(material, unreal.MaterialExpressionTextureSample, -700, -200)
        sample.set_editor_property("texture", texture)
        color, color_pin = sample, ""
    else:
        color_pin = "XYZ Texture"
    tinted = NODES.create_material_expression(material, unreal.MaterialExpressionMultiply, -300, -200)
    required(NODES.connect_material_expressions(color, color_pin, tinted, "A"), f"{name}: tinta A")
    required(NODES.connect_material_expressions(constant(material, tint, -500, -60), "", tinted, "B"), f"{name}: tinta B")
    result = tinted
    large = world_aligned(material, "WorldAlignedTexture", macro, 2300.0, -700, 200)
    if large is not None:
        lerp = NODES.create_material_expression(material, unreal.MaterialExpressionLinearInterpolate, -300, 160)
        lerp.set_editor_property("const_a", 0.80)
        lerp.set_editor_property("const_b", 1.20)
        varied = NODES.create_material_expression(material, unreal.MaterialExpressionMultiply, -120, -80)
        if (NODES.connect_material_expressions(large, "XYZ Texture", lerp, "Alpha") and
                NODES.connect_material_expressions(tinted, "", varied, "A") and
                NODES.connect_material_expressions(lerp, "", varied, "B")):
            result = varied
        else:
            unreal.log_warning(f"Street Rail: variazione larga non collegata per {name}.")
    connect(material, result, unreal.MaterialProperty.MP_BASE_COLOR)
    connect(material, constant(material, roughness, -120, 120), unreal.MaterialProperty.MP_ROUGHNESS)
    bumps = world_aligned(material, "WorldAlignedNormal", normal, 400.0, -700, 560)
    if bumps is not None and NODES.connect_material_property(bumps, "XYZ Texture", unreal.MaterialProperty.MP_NORMAL):
        # WorldAlignedNormal dà normali nello spazio del mondo.
        material.set_editor_property("tangent_space_normal", False)
    else:
        unreal.log_warning(f"Street Rail: normal map non collegata per {name}.")
    return finish(material, path)


def make_glass():
    material, path = new_material("Glass")
    material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    material.set_editor_property("two_sided", True)
    material.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE)
    connect(material, constant(material, (0.45, 0.58, 0.64), -420, -160), unreal.MaterialProperty.MP_BASE_COLOR)
    connect(material, constant(material, 0.06, -420, -40), unreal.MaterialProperty.MP_ROUGHNESS)
    connect(material, constant(material, 0.9, -420, 40), unreal.MaterialProperty.MP_SPECULAR)
    connect(material, constant(material, 0.32, -420, 120), unreal.MaterialProperty.MP_OPACITY)
    return finish(material, path)


def make_led():
    """Striscia LED accesa (di notte)."""
    material, path = new_material("Led")
    connect(material, constant(material, (0.05, 0.05, 0.05), -420, -160), unreal.MaterialProperty.MP_BASE_COLOR)
    connect(material, constant(material, (6.0, 5.0, 3.6), -420, 0), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    connect(material, constant(material, 0.4, -420, 120), unreal.MaterialProperty.MP_ROUGHNESS)
    return finish(material, path)


def make_led_off():
    """Striscia LED spenta (di giorno): diffusore opalino senza emissione."""
    return make_solid("LedOff", (0.30, 0.29, 0.27), 0.35)


def import_texture(name, **settings):
    texture = import_file(ART / f"T_{PREFIX}_{name}.png", f"{MOUNT}/Textures", refresh=True)
    if settings:
        set_props(texture, **settings)
        required(ASSETS.save_loaded_asset(texture, only_if_is_dirty=False), name)
    return texture


def import_mesh(row, surfaces):
    name = f"SM_{PREFIX}_{row['id']}"
    option = unreal.FbxImportUI()
    set_props(option, automated_import_should_detect_type=False,
              mesh_type_to_import=unreal.FBXImportType.FBXIT_STATIC_MESH,
              import_mesh=True, import_as_skeletal=False, import_materials=False, import_textures=False,
              reset_to_fbx_on_material_conflict=True)
    mesh_options = option.get_editor_property("static_mesh_import_data")
    set_props(mesh_options, auto_generate_collision=False, one_convex_hull_per_ucx=True,
              combine_meshes=False, generate_lightmap_u_vs=False, reorder_material_to_fbx_order=True,
              convert_scene=True, convert_scene_unit=True, force_front_x_axis=False)
    mesh = import_file(ART / f"{name}.fbx", f"{MOUNT}/Meshes", option, refresh=True)
    bounds = mesh.get_bounding_box()
    measured = [(bounds.min.x, bounds.min.y, bounds.min.z), (bounds.max.x, bounds.max.y, bounds.max.z)]
    if any(abs(a - b) > 2.0 for actual, expected in zip(measured, row["bounds"]) for a, b in zip(actual, expected)):
        raise RuntimeError(f"{name}: misure importate {measured}, attese {row['bounds']} in cm.")
    mesh_tools = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    hull_count = mesh_tools.get_convex_collision_count(mesh)
    if hull_count != row["collision_hulls"]:
        raise RuntimeError(f"{name}: {hull_count} gusci di collisione importati, attesi {row['collision_hulls']}.")
    for slot in row["materials"]:
        index = mesh.get_material_index(slot)
        if index < 0:
            raise RuntimeError(f"{name}: manca il materiale {slot}.")
        mesh.set_material(index, surfaces[slot])
    required(ASSETS.save_loaded_asset(mesh, only_if_is_dirty=False), name)
    return mesh


def native(name):
    path = f"/Script/{PREFIX}.{name}"
    return required(unreal.load_class(None, path), f"Classe nativa non compilata: {path}")


def vanilla(path):
    return required(ASSETS.load_blueprint_class(f"/Game/FactoryGame/{path}"), f"Risorsa del gioco assente: {path}")


def item(cls, amount):
    entry = unreal.ItemAmount()
    set_props(entry, item_class=cls, amount=amount)
    return entry


# Tutti i testi visibili in gioco sono in inglese.
TONE_DETAILS = {
    "Light": "Light concrete with dark steel trim.",
    "Dark": "Dark concrete with satin steel trim.",
}
TRACK_DETAILS = {
    "Single": "One track on a 12 m deck.",
    "Double": "Two tracks 9 m apart on a 20 m deck.",
}
HOW_TO = ("Click the ground, rocks, a foundation or the free end of a Street Rail viaduct or junction of the same "
          "width. Away from an end, raise the point with your aim (up to 300 m) and click. Do the same for the end. "
          "The game's own railway is laid on the deck: it joins the next viaduct, junction and free track ends at "
          "both ends, and trains run on it. Up to 1 km between the ends, grades up to 28 %. Double track runs on the "
          "right, each track one way, with block signals along it (their cost is added). Box girder deeper over the "
          "Y piers, which reach down to the ground; glass parapets, LED strips and lamp posts that light up at night.")

# Incroci: id in Junctions.json, nome in gioco (al massimo 22 caratteri con larghezza e tinta), descrizione.
JUNCTION_KINDS = {
    "YLeft": ("Y Left", "Y junction: a straight line with a branch turning 30 degrees to the left."),
    "YRight": ("Y Right", "Y junction: a straight line with a branch turning 30 degrees to the right."),
    "T": ("T", "T junction: a straight line with a branch at 90 degrees to the right, with curves from both sides."),
    "Cross": ("Diamond", "Diamond crossing: two lines crossing at 90 degrees, without switches."),
    "CrossCurves": ("4-Way", "Four-way junction: two lines crossing at 90 degrees, with curves between all arms."),
}
JUNCTION_TRACKS = {
    "Single": "One track on a 12 m deck, used both ways.",
    "Double": "Two tracks 9 m apart on a 20 m deck, right-hand running.",
}
JUNCTION_HOW_TO = ("Aim at the free end of a Street Rail viaduct of the same width and it snaps on: scroll to choose "
                   "which arm attaches. Elsewhere it sits on the ground, rocks or a foundation: scroll to turn it. "
                   "The game's railway, switches and signals come with it, joined to the viaducts and free track ends "
                   "at its arms: a path signal on every track entering the junction and a block signal on every track "
                   "leaving it (their cost is added). Piers reach down to the ground; lamp posts light up at night.")

# Asset, nome in gioco (al massimo 22 caratteri), binari, tinta, larghezza (cm), assi dei binari (cm),
# costo ogni 16 m: calcestruzzo, travi d'acciaio, tubi d'acciaio.
VARIANTS = (
    ("SingleLight", "Single Track (Light)", "Single", "Light", 1200.0, [0.0], 6, 2, 2),
    ("SingleDark", "Single Track (Dark)", "Single", "Dark", 1200.0, [0.0], 6, 2, 2),
    ("DoubleLight", "Double Track (Light)", "Double", "Light", 2000.0, [-450.0, 450.0], 10, 4, 4),
    ("DoubleDark", "Double Track (Dark)", "Double", "Dark", 2000.0, [-450.0, 450.0], 10, 4, 4),
)


def main():
    pieces = {row["id"]: row for row in json.loads((ART / "Pieces.json").read_text(encoding="utf-8"))}
    viaduct_base, hologram_base, descriptor_base, recipe_base, schematic_base, module_base = (
        native(f"{PREFIX}{name}") for name in ("Viaduct", "Hologram", "Descriptor", "Recipe", "Schematic", "WorldModule")
    )
    cement = vanilla("Resource/Parts/Cement/Desc_Cement")
    steel_beam = vanilla("Resource/Parts/SteelPlate/Desc_SteelPlate")
    steel_pipe = vanilla("Resource/Parts/SteelPipe/Desc_SteelPipe")
    track_class = vanilla("Buildable/Factory/Train/Track/Build_RailroadTrack")
    track_recipe = vanilla("Recipes/Buildings/Recipe_RailroadTrack")
    block_signal = vanilla("Buildable/Factory/Train/Signal/Build_RailroadBlockSignal")
    block_signal_recipe = vanilla("Buildable/Factory/Train/Signal/Recipe_RailroadBlockSignal")
    path_signal = vanilla("Buildable/Factory/Train/Signal/Build_RailroadPathSignal")
    path_signal_recipe = vanilla("Buildable/Factory/Train/Signal/Recipe_RailroadPathSignal")
    switch_control = vanilla("Buildable/Factory/Train/SwitchControl/Build_RailroadSwitchControl")
    switch_control_recipe = vanilla("Recipes/Buildings/Recipe_RailroadSwitchControl")
    build_gun = vanilla("Equipment/BuildGun/BP_BuildGun")
    junction_base, junction_hologram_base = native(f"{PREFIX}Junction"), native(f"{PREFIX}JunctionHologram")

    world = unreal.TextureGroup.TEXTUREGROUP_WORLD
    textures = {name: import_texture(name, lod_group=world) for name in ("ConcreteLight", "ConcreteDark")}
    normal = import_texture("ConcreteNormal", srgb=False, lod_group=unreal.TextureGroup.TEXTUREGROUP_WORLD_NORMAL_MAP,
                            compression_settings=unreal.TextureCompressionSettings.TC_NORMALMAP)
    macro = import_texture("ConcreteMacro", lod_group=world)
    concrete = {
        "Light": make_concrete("ConcreteLight", textures["ConcreteLight"], normal, macro, 0.88, (1.0, 1.0, 1.0)),
        "Dark": make_concrete("ConcreteDark", textures["ConcreteDark"], normal, macro, 0.78, (1.0, 1.0, 1.0)),
    }
    led_on, led_off = make_led(), make_led_off()
    trim = {
        "Light": make_solid("TrimDark", (0.030, 0.033, 0.037), 0.42, metallic=0.6),
        "Dark": make_solid("TrimSatin", (0.62, 0.63, 0.65), 0.32, metallic=0.9),
    }
    surfaces = {
        "Structure": concrete["Light"],
        "Trim": trim["Light"],
        "Glass": make_glass(),
        "Led": led_on,
        "Duct": make_solid("Duct", (0.075, 0.076, 0.078), 0.9),
        "Paint": make_solid("Paint", (0.72, 0.48, 0.04), 0.6),
    }
    meshes = {name: import_mesh(row, surfaces) for name, row in pieces.items()}

    icon_size = unreal.DeprecateSlateVector2D()
    set_props(icon_size, x=128, y=128)
    category_icon = import_file(ART / f"I_{PREFIX}_Category.png", f"{MOUNT}/Icons", refresh=True)
    category_brush = unreal.SlateBrush(resource_object=category_icon, draw_as=unreal.SlateBrushDrawType.IMAGE,
                                       image_size=icon_size)
    category = write_blueprint(f"{MOUNT}/Build/BC_{PREFIX}", unreal.FGBuildCategory,
                               m_display_name="Street Rail", m_menu_priority=952.0, m_category_icon=category_brush)
    group = write_blueprint(f"{MOUNT}/Build/SC_{PREFIX}_Viaducts", unreal.FGBuildSubCategory,
                            m_display_name="Rail Viaducts", m_menu_priority=0.0)
    hologram = write_blueprint(f"{MOUNT}/Build/Holo_{PREFIX}", hologram_base)

    recipes = []
    title_icon = None
    # Lampioni: la mesh del lampione del gioco (Street Light), alta e con la sua lampada.
    street_light = required(unreal.load_asset("/Game/FactoryGame/Buildable/Factory/StreetLight/Mesh/StreetLight_static"),
                            "Risorsa del gioco assente: StreetLight_static")
    for part, label, tracks, tone, width, offsets, concrete_cost, beams, pipes in VARIANTS:
        icon = import_file(ART / f"I_{PREFIX}_{part}.png", f"{MOUNT}/Icons", refresh=True)
        title_icon = title_icon or icon
        deck = "Deck12" if width < 1500 else "Deck20"
        box = "Box12" if width < 1500 else "Box20"
        location = f"{MOUNT}/Build/{part}"
        description = " ".join([TRACK_DETAILS[tracks], TONE_DETAILS[tone], HOW_TO])
        viaduct = write_blueprint(
            f"{location}/Build_{PREFIX}_{part}", viaduct_base,
            m_display_name=label, m_description=description, m_hologram_class=hologram,
            deck_width=width, track_offsets=offsets, deck_mesh=meshes[deck], box_mesh=meshes[box],
            pier_trunk_mesh=meshes["PierTrunk"], pier_arm_mesh=meshes["PierArm"], pier_foot_mesh=meshes["PierFoot"],
            lamp_mesh=street_light, structure_material=concrete[tone], trim_material=trim[tone],
            led_on_material=led_on, led_off_material=led_off, track_class=track_class, track_recipe=track_recipe,
            block_signal_class=block_signal, block_signal_recipe=block_signal_recipe)
        descriptor = write_blueprint(f"{location}/Desc_{PREFIX}_{part}", descriptor_base, m_buildable_class=viaduct,
                                     m_category=category, m_sub_categories=[group], m_small_icon=icon,
                                     m_persistent_big_icon=icon, m_menu_priority=float(len(recipes)))
        recipes.append(write_blueprint(
            f"{location}/Recipe_{PREFIX}_{part}", recipe_base, m_product=[item(descriptor, 1)],
            m_ingredients=[item(cement, concrete_cost), item(steel_beam, beams), item(steel_pipe, pipes)],
            m_produced_in=[build_gun]))

    # Incroci: un blocco per tipo, larghezza e tinta, nel sottomenu "Rail Junctions".
    junction_group = write_blueprint(f"{MOUNT}/Build/SC_{PREFIX}_Junctions", unreal.FGBuildSubCategory,
                                     m_display_name="Rail Junctions", m_menu_priority=1.0)
    junction_hologram = write_blueprint(f"{MOUNT}/Build/Holo_{PREFIX}_Junction", junction_hologram_base)
    junction_rows = json.loads((ART / "Junctions.json").read_text(encoding="utf-8"))
    vector = lambda v: unreal.Vector(*v)
    for row in junction_rows:
        kind_label, kind_text = JUNCTION_KINDS[row["kind"]]
        tracks = "Single" if row["width"] < 1500 else "Double"
        concrete_cost, beams, pipes = next((v[6], v[7], v[8]) for v in VARIANTS if v[2] == tracks)
        sections = row["area"] / (row["width"] / 100.0) / 16.0      # come tanti tratti di 16 m di viadotto
        rail_parts = math.ceil(row["track_length"] / 8.0)           # come i viadotti: 1 trave e 1 tubo ogni 8 m
        data = dict(
            deck_width=row["width"],
            ports=[unreal.Transform(vector(p["location"]), unreal.Rotator(roll=0.0, pitch=0.0, yaw=p["yaw"]))
                   for p in row["ports"]],
            track_paths=[unreal.StreetRailTrackPath(points=[vector(v) for v in t["points"]],
                                                    tangents=[vector(v) for v in t["tangents"]])
                         for t in row["tracks"]],
            signals=[unreal.StreetRailSignalSpec(guarded_path=sig["guarded"][0], guarded_end=sig["guarded"][1],
                                                 observed_path=sig["observed"][0], observed_end=sig["observed"][1],
                                                 path_signal=sig["path"]) for sig in row["signals"]],
            pier_points=[vector(p) for p in row["piers"]],
            lamp_points=[unreal.Transform(vector(l["location"]), unreal.Rotator(roll=0.0, pitch=0.0, yaw=l["yaw"]))
                         for l in row["lamps"]],
            ground_samples=[vector(g) for g in row["ground"]],
            clearance_boxes=[unreal.StreetRailBox(center=vector(b["center"]), extent=vector(b["extent"]), yaw=b["yaw"])
                             for b in row["clearance"]],
            deck_mesh=meshes[f"{row['id']}Deck"], box_mesh=meshes[f"{row['id']}Box"],
            pier_trunk_mesh=meshes["PierTrunk"], pier_foot_mesh=meshes["PierFoot"], lamp_mesh=street_light,
            led_on_material=led_on, led_off_material=led_off,
            track_class=track_class, track_recipe=track_recipe,
            block_signal_class=block_signal, block_signal_recipe=block_signal_recipe,
            path_signal_class=path_signal, path_signal_recipe=path_signal_recipe,
            switch_control_class=switch_control, switch_control_recipe=switch_control_recipe)
        for tone in ("Light", "Dark"):
            part = f"J{row['kind']}{tracks}{tone}"
            label = f"{kind_label} {tracks} ({tone})"
            if len(label) > 22:
                raise RuntimeError(f"Nome troppo lungo: {label}")
            location = f"{MOUNT}/Build/Junctions/{part}"
            icon = import_file(ART / f"I_{PREFIX}_{part}.png", f"{MOUNT}/Icons", refresh=True)
            description = " ".join([kind_text, JUNCTION_TRACKS[tracks], TONE_DETAILS[tone], JUNCTION_HOW_TO])
            junction = write_blueprint(
                f"{location}/Build_{PREFIX}_{part}", junction_base, m_display_name=label, m_description=description,
                m_hologram_class=junction_hologram, structure_material=concrete[tone], trim_material=trim[tone],
                **data)
            descriptor = write_blueprint(f"{location}/Desc_{PREFIX}_{part}", descriptor_base,
                                         m_buildable_class=junction, m_category=category,
                                         m_sub_categories=[junction_group], m_small_icon=icon,
                                         m_persistent_big_icon=icon, m_menu_priority=float(len(recipes)))
            recipes.append(write_blueprint(
                f"{location}/Recipe_{PREFIX}_{part}", recipe_base, m_product=[item(descriptor, 1)],
                m_ingredients=[item(cement, max(1, round(sections * concrete_cost))),
                               item(steel_beam, max(1, rail_parts)), item(steel_pipe, max(1, rail_parts))],
                m_produced_in=[build_gun]))

    brush = unreal.SlateBrush(resource_object=required(title_icon, "Icona HUB assente"),
                             draw_as=unreal.SlateBrushDrawType.IMAGE, image_size=icon_size)
    schematic = write_blueprint(f"{MOUNT}/Progression/Milestone_{PREFIX}", schematic_base, viaduct_recipes=recipes,
                                m_display_name="Street Rail",
                                m_description="Unlocks flexible rail viaducts that carry the game's own railway, "
                                              "with one or two tracks, in light or dark concrete, and prefabricated "
                                              "junctions with switches and signals.",
                                m_cost=[item(cement, 100)], m_schematic_icon=brush, m_small_schematic_icon=title_icon)
    write_blueprint(f"{MOUNT}/Init_{PREFIX}", module_base, m_schematics=[schematic])
    unreal.log(f"Street Rail: {len(recipes)} moduli pronti per Alpakit.")


if __name__ == "__main__":
    main()
