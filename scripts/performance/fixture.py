"""Stage a benchmark run with immutable input hashes and private writable storage."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def stage(args):
    output = args.output.resolve()
    save_folders = ("player", "universe", "universeclient")
    assets = [p.resolve(strict=True) for p in args.asset]
    mods = [p.resolve(strict=True) for p in args.mod]
    binary = args.binary.resolve(strict=True)
    if any(p.suffix.lower() != ".pak" or not p.is_file() for p in assets):
        raise ValueError("Base assets must be PAK files")
    if any(not p.is_dir() and (p.suffix.lower() != ".pak" or not p.is_file()) for p in mods):
        raise ValueError("MODs must be PAK files or local development source directories")
    if {p.name for p in assets} != {"packed.pak", "opensb.pak"} or len(assets) != 2:
        raise ValueError("Provide one packed.pak and one opensb.pak")
    if (args.profile == "M0" and mods) or (args.profile != "M0" and not mods):
        raise ValueError("M0 takes no extra MODs; M1 and M2 require explicit MODs")
    if len(set(mods)) != len(mods):
        raise ValueError("Duplicate MOD source")
    if not re.fullmatch(r"[0-9a-f]{40}", args.revision):
        raise ValueError("Specify the full Git revision")
    if not 1 <= args.port <= 65535:
        raise ValueError("Specify a valid loopback port")
    if args.window_size and min(args.window_size) < 1:
        raise ValueError("Window dimensions must be positive")
    if args.fullscreen_size and min(args.fullscreen_size) < 1:
        raise ValueError("Fullscreen dimensions must be positive")
    if args.zoom is not None and not 1 <= args.zoom <= 6:
        raise ValueError("Fixture zoom must be between 1 and 6")
    if any(p.is_dir() and p in output.parents for p in mods):
        raise ValueError("Run output cannot be inside a MOD source")
    source_storage = args.seed_storage.resolve(strict=True) if args.seed_storage else None
    if source_storage and not source_storage.is_dir():
        raise ValueError("Seed storage must be a directory")
    if source_storage and source_storage in output.parents:
        raise ValueError("Run output cannot be inside the seed storage")
    if args.autojoin and (not source_storage or len(list((source_storage / "player").glob("*.player"))) != 1):
        raise ValueError("Autojoin requires an offline checkpoint with one saved player")
    if args.export_base_checkpoint and (args.profile != "M0" or source_storage):
        raise ValueError("Base checkpoint export requires an empty M0 test run")
    if args.reload_at_tick is not None and (args.autojoin != "singleplayer" or not 1 <= args.reload_at_tick <= 1200):
        raise ValueError("Reload requires a single-player fixture with a world tick from 1 to 1200")
    input_schedule = None
    if args.input_schedule:
        schedule_file = args.input_schedule.resolve(strict=True)
        input_schedule = {
            "sha256": digest(schedule_file),
            "schedule": json.loads(schedule_file.read_text(encoding="utf-8")),
        }
    output.mkdir(parents=True, exist_ok=False)
    storage = output / "storage"
    if source_storage:
        # Copy the offline checkpoint payload. Generate runtime config below.
        for name in save_folders:
            source = source_storage / name
            if source.is_dir():
                shutil.copytree(source, storage / name, ignore=shutil.ignore_patterns("*.lock"))
    storage.mkdir(exist_ok=True)
    (output / "logs").mkdir()
    (output / "mods").mkdir()
    staged = []
    for index, source in enumerate(mods, 1):
        path = output / "mods" / f"{index:02d}-{source.name}"
        if source.is_dir():
            shutil.copytree(source, path)
        else:
            shutil.copy2(source, path)
        staged.append(path)
    sources = assets + staged
    config = {
        "includeUGC": False,
        "gameServerBind": "127.0.0.1",
        "gameServerPort": args.port,
        "runQueryServer": False,
        "runRconServer": False,
        "allowAdminCommandsFromAnyone": False,
    }
    if args.telemetry:
        config["performanceTelemetry"] = True
    if args.fidelity:
        config["serverFidelity"] = args.fidelity
    if args.autojoin:
        config.update({
            "performanceFixtureAutoJoin": args.autojoin,
            "clientIPJoinable": False,
            "clientP2PJoinable": False,
        })
    if args.enable_imgui:
        config["safe"] = {"enableImGui": True}
    if args.export_base_checkpoint:
        config["performanceExportBaseCheckpoint"] = True
    if args.reload_at_tick is not None:
        config["performanceFixtureReloadTick"] = args.reload_at_tick
    if args.window_size:
        config.update({"windowedResolution": args.window_size, "fullscreen": False,
                       "borderless": False, "maximized": False})
    elif args.fullscreen_size:
        config.update({"fullscreenResolution": args.fullscreen_size, "fullscreen": True,
                       "borderless": False, "maximized": False})
    elif args.borderless:
        config.update({"fullscreen": False, "borderless": True, "maximized": False})
    if args.antialiasing is not None:
        config["antiAliasing"] = args.antialiasing
    if args.zoom is not None:
        config["zoomLevel"] = args.zoom
    if args.vsync is not None:
        config["vsync"] = args.vsync
    render_config = {}
    if args.render_fps is not None:
        render_config["targetFps"] = args.render_fps
    if args.unfocused_fps is not None:
        render_config["unfocusedFps"] = args.unfocused_fps
    if args.adaptive_vsync is not None:
        render_config["adaptiveVsync"] = args.adaptive_vsync
    if args.fixed_vsync_phase_alignment is not None:
        render_config["fixedVsyncPhaseAlignment"] = args.fixed_vsync_phase_alignment
    if args.present_during_catchup is not None:
        render_config["presentDuringCatchup"] = args.present_during_catchup
    if args.tick_phase_alignment is not None:
        render_config["tickPhaseAlignment"] = args.tick_phase_alignment
    if args.render_interpolation is not None:
        render_config["interpolation"] = args.render_interpolation
    if render_config:
        config["performance"] = {"render": render_config}
    cpu_config = {}
    if args.cpu_workers is not None:
        cpu_config["workers"] = args.cpu_workers
    if args.verify_tile_preparation:
        cpu_config["verifyTilePreparation"] = True
    if args.tile_lookahead:
        cpu_config["tileLookahead"] = True
    if cpu_config:
        config.setdefault("performance", {})["cpu"] = cpu_config
    # The game creates each role's runtime config with the appropriate schema.
    # Boot defaults carry the same fixture values without a placeholder config.
    write_json(output / "sbinit.config", {
        "assetDirectories": [],
        "assetSources": [p.as_posix() for p in sources],
        "storageDirectory": storage.as_posix(),
        "logDirectory": (output / "logs").as_posix(),
        "includeUGC": False,
        "defaultConfiguration": config,
    })
    write_json(output / "fixture.json", {
        "revision": args.revision,
        "binary": {"path": binary.as_posix(), "sha256": digest(binary)},
        "profile": args.profile,
        "scenario": args.scenario,
        "requested_asset_order": [
            {
                "name": original.name, "source": original.as_posix(), "path": path.as_posix(),
                "files": [
                    {"path": member.relative_to(path).as_posix(), "sha256": digest(member)}
                    for member in sorted(path.rglob("*")) if member.is_file()
                ] if path.is_dir() else [{"path": path.name, "sha256": digest(path)}],
            }
            for original, path in zip(assets + mods, sources)
        ],
        "starting_save": [
            {"path": p.relative_to(storage).as_posix(), "sha256": digest(p)}
            for folder in save_folders for p in sorted((storage / folder).rglob("*"))
            if p.is_file()
        ],
        "checkpoint": args.checkpoint,
        "toolchain": args.toolchain,
        "hardware": args.hardware,
        "display": {"target_hz": args.target_hz, "observed_hz": None},
        "start_tick": None,
        "input_schedule": input_schedule,
        "config": config,
    })
    print(output / "sbinit.config")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--revision", required=True)
    parser.add_argument("--profile", required=True, choices=("M0", "M1", "M2"))
    parser.add_argument("--scenario", required=True)
    parser.add_argument("--asset", action="append", type=Path, required=True)
    parser.add_argument("--mod", action="append", type=Path, default=[])
    parser.add_argument("--seed-storage", type=Path)
    parser.add_argument("--checkpoint")
    parser.add_argument("--input-schedule", type=Path)
    parser.add_argument("--toolchain")
    parser.add_argument("--hardware")
    parser.add_argument("--target-hz", type=float)
    window = parser.add_mutually_exclusive_group()
    window.add_argument("--window-size", type=int, nargs=2, metavar=("WIDTH", "HEIGHT"))
    window.add_argument("--fullscreen-size", type=int, nargs=2, metavar=("WIDTH", "HEIGHT"))
    window.add_argument("--borderless", action="store_true")
    parser.add_argument("--zoom", type=float)
    parser.add_argument("--antialiasing", action=argparse.BooleanOptionalAction)
    parser.add_argument("--vsync", action=argparse.BooleanOptionalAction)
    parser.add_argument("--adaptive-vsync", action=argparse.BooleanOptionalAction)
    parser.add_argument("--fixed-vsync-phase-alignment", action=argparse.BooleanOptionalAction)
    parser.add_argument("--present-during-catchup", action=argparse.BooleanOptionalAction)
    parser.add_argument("--tick-phase-alignment", action=argparse.BooleanOptionalAction)
    parser.add_argument("--cpu-workers", type=int, choices=range(17), metavar="COUNT")
    parser.add_argument("--verify-tile-preparation", action="store_true")
    parser.add_argument("--tile-lookahead", action="store_true")
    parser.add_argument("--reload-at-tick", type=int)
    parser.add_argument("--enable-imgui", action="store_true")
    parser.add_argument("--render-fps", type=int, choices=range(241), metavar="FPS")
    parser.add_argument("--unfocused-fps", type=int, choices=range(1, 241), metavar="FPS")
    parser.add_argument("--render-interpolation", choices=("compatible", "off"))
    parser.add_argument("--fidelity", choices=("minimum", "low", "medium", "high", "automatic"))
    parser.add_argument("--autojoin", choices=("singleplayer", "loopback"))
    parser.add_argument("--export-base-checkpoint", action="store_true")
    parser.add_argument("--port", type=int, default=32120, metavar="PORT")
    parser.add_argument("--telemetry", action="store_true")
    arguments = parser.parse_args()
    try:
        stage(arguments)
    except (OSError, ValueError) as error:
        parser.error(str(error))
