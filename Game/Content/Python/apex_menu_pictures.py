"""Imports the track pictures of Game/SourceArt/Menu (made by scripts/bake_track_pictures.sh) to /Game/NeonApex/Menu.

T_Track_<Name>_<n>.jpg   full-screen pictures for the track screen and the loading cover
T_Track_<Name>_Thumb.jpg the track strip

Headless: UnrealEditor Game/NeonApex.uproject -run=pythonscript -script=<this file> -nullrhi
"""

import glob
import os

import unreal

DIR = "/Game/NeonApex/Menu"
SRC = os.path.normpath(os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "Menu"))


def main():
    files = sorted(glob.glob(os.path.join(SRC, "T_Track_*.jpg")))
    tasks = []
    for path in files:
        task = unreal.AssetImportTask()
        task.filename = path
        task.destination_path = DIR
        task.destination_name = os.path.splitext(os.path.basename(path))[0]
        task.replace_existing = True
        task.automated = True
        task.save = False
        tasks.append(task)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
    failed = 0
    for path in files:
        name = os.path.splitext(os.path.basename(path))[0]
        tex = unreal.EditorAssetLibrary.load_asset("{}/{}".format(DIR, name))
        if not isinstance(tex, unreal.Texture2D):
            unreal.log_error("apex_menu_pictures: {} was not imported".format(name))
            failed += 1
            continue
        # BC7 keeps the soft skies free of blocks. Drawn about 1:1, so no mips.
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_BC7)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
        tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        tex.set_editor_property("never_stream", True)
        tex.set_editor_property("srgb", True)
        unreal.EditorAssetLibrary.save_loaded_asset(tex, only_if_is_dirty=False)
        unreal.log("apex_menu_pictures: {} {}x{}".format(name, tex.blueprint_get_size_x(), tex.blueprint_get_size_y()))
    unreal.log("APEX_MENU_PICTURES: {} ({} pictures)".format("FAILED" if failed or not files else "OK", len(files)))
    return failed


if __name__ == "__main__":
    if main():
        raise RuntimeError("apex_menu_pictures failed")
