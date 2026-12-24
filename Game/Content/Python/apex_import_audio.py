"""NITRO RIFT - imports the recorded-style sound set (Unreal Editor Python). Safe to run any number of times.

Source:  Game/SourceArt/Audio/*.wav + manifest.json (original sounds made for this game; category, loop, channels, ...)
Result:  /Game/NeonApex/Audio/<name>   USoundWave, one per manifest entry, played by ApexSampleAudio.cpp

Import settings, all from the manifest:
  looping       = manifest "loop"
  channels      = as in the file: mono for anything placed in the world, stereo for the player's own car, places and UI
  compression   one-shots and short loops: PCM (sample exact, so loop joins stay clean)
                21 s place beds (Amb*):    ADPCM (a quarter of the size, still an exact frame count)
  loading       ForceInline: the whole sound comes in with the asset. ApexSampleAudio decodes every sound to memory in the
                background when a map opens and then drops the asset, so nothing is read or decoded when a sound starts.

Cooking: /Game/NeonApex is in DirectoriesToAlwaysCook (DefaultGame.ini), so the folder is always packaged.
A wave is only re-imported when its source file or its settings changed (metadata tag ApexSrc).

Runs from apex_setup.py, or on its own:
  UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script=<abs path to this file> -unattended -nullrhi -stdout
The last line is "APEX_AUDIO: OK ..." or "APEX_AUDIO: FAILED ...".
"""

import hashlib
import json
import os

import unreal

PREFIX = "[apex_audio]"
DEST = "/Game/NeonApex/Audio"
TAG = "ApexSrc"
VERSION = "1"   # bump to force a re-import after changing the settings below

EAL = unreal.EditorAssetLibrary


def source_dir():
    return os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "Audio")


def file_stamp(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()[:16]


def compression_for(name):
    kind = unreal.SoundAssetCompressionType
    return kind.ADPCM if name.startswith("Amb") else kind.PCM


def import_wave(entry, folder):
    """Returns "new", "same" or raises."""
    name = entry["name"]
    src = os.path.join(folder, name + ".wav")
    if not os.path.isfile(src):
        raise RuntimeError("source file missing: {}".format(src))
    asset_path = "{}/{}".format(DEST, name)
    comp = compression_for(name)
    stamp = "{}:{}:{}:{}".format(VERSION, file_stamp(src), int(bool(entry["loop"])), str(comp).split(".")[-1])

    old = EAL.load_asset(asset_path) if EAL.does_asset_exist(asset_path) else None
    if old is not None and EAL.get_metadata_tag(old, TAG) == stamp:
        return "same"

    factory = unreal.SoundFactory()
    factory.set_editor_property("auto_create_cue", False)
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", src)
    task.set_editor_property("destination_path", DEST)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", False)
    task.set_editor_property("factory", factory)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

    wave = EAL.load_asset(asset_path)
    if not isinstance(wave, unreal.SoundWave):
        raise RuntimeError("import made no SoundWave at {}".format(asset_path))
    wave.set_editor_property("looping", bool(entry["loop"]))
    wave.set_editor_property("sound_asset_compression_type", comp)
    wave.set_editor_property("loading_behavior", unreal.SoundWaveLoadingBehavior.FORCE_INLINE)
    want = 1 if entry["channels"] == "mono" else 2
    have = int(wave.get_editor_property("num_channels"))
    if have != want:
        raise RuntimeError("{} has {} channels, the manifest says {}".format(name, have, want))
    EAL.set_metadata_tag(wave, TAG, stamp)
    if not EAL.save_loaded_asset(wave, False):
        raise RuntimeError("could not save {}".format(asset_path))
    return "new"


def run():
    folder = source_dir()
    manifest = os.path.join(folder, "manifest.json")
    if not os.path.isfile(manifest):
        # The game keeps its synthesized sounds when the samples are missing.
        unreal.log_warning("{} no {}: nothing imported".format(PREFIX, manifest))
        unreal.log("APEX_AUDIO: OK (no source)")
        return 0
    with open(manifest, "r", encoding="utf-8") as f:
        entries = json.load(f)
    if not EAL.does_directory_exist(DEST):
        EAL.make_directory(DEST)

    count = {"new": 0, "same": 0}
    errors = 0
    for entry in entries:
        try:
            count[import_wave(entry, folder)] += 1
        except Exception as exc:  # noqa: BLE001
            errors += 1
            unreal.log_error("{} ERROR: {}: {}".format(PREFIX, entry.get("name", "?"), exc))
    names = {e["name"] for e in entries}
    for path in EAL.list_assets(DEST, recursive=False):
        asset = path.split("/")[-1].split(".")[0]
        if asset not in names:
            unreal.log_warning("{} {} is not in the manifest (left alone)".format(PREFIX, asset))
    unreal.log("APEX_AUDIO: {} ({} imported, {} unchanged, {} errors, {} in the manifest)".format(
        "FAILED" if errors else "OK", count["new"], count["same"], errors, len(entries)))
    return errors


# Unreal's -script runner executes the file as __main__; apex_setup.py imports it and calls run().
if __name__ != "apex_import_audio":
    if run():
        raise RuntimeError("apex_import_audio failed")
