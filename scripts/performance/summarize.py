"""Summarize one OpenStarbound engine capture using the Phase 0 frame metrics."""

import argparse
from collections import defaultdict
import csv
import json
import math
from pathlib import Path


NS_PER_MS = 1_000_000


def distribution(samples):
    if not samples:
        return None
    ordered = sorted(samples)
    return {
        "count": len(ordered),
        "p50_ms": ordered[math.ceil(0.50 * len(ordered)) - 1],
        "p95_ms": ordered[math.ceil(0.95 * len(ordered)) - 1],
        "p99_ms": ordered[math.ceil(0.99 * len(ordered)) - 1],
        "max_ms": ordered[-1],
    }


def frame_intervals(stamps, budget_ms):
    if len(stamps) < 2:
        return None
    intervals = [(b - a) / NS_PER_MS for a, b in zip(stamps, stamps[1:])]
    return interval_metrics(intervals, budget_ms)


def interval_metrics(intervals, budget_ms):
    if not intervals:
        return None
    if min(intervals) <= 0:
        raise ValueError("Frame intervals must be positive")
    slow_count = math.ceil(len(intervals) / 100)
    slowest = sorted(intervals, reverse=True)[:slow_count]
    hitch = max(2 * budget_ms, 25)
    return {
        **distribution(intervals),
        "average_fps": 1000 * len(intervals) / sum(intervals),
        "one_percent_low_fps": 1000 * slow_count / sum(slowest),
        "hitch_threshold_ms": hitch,
        "hitches": sum(x > hitch for x in intervals),
        "over_50_ms": sum(x > 50 for x in intervals),
        "over_100_ms": sum(x > 100 for x in intervals),
    }


def presentmon(path, target_hz):
    if not math.isfinite(target_hz) or target_hz <= 0:
        raise ValueError("Target Hz must be positive and finite")

    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    if not rows:
        raise ValueError("No PresentMon rows")
    sources = {(row["ProcessID"], row["SwapChainAddress"]) for row in rows}
    if len(sources) != 1:
        raise ValueError("Filter PresentMon output to one process and one swap chain")
    budget = 1000 / target_hz

    def positive(row, key):
        field = row.get(key)
        if field in (None, "", "NA", "N/A"):
            return None
        value = float(field)
        return value if math.isfinite(value) and value > 0 else None

    presented = [v for row in rows[1:] if (v := positive(row, "msBetweenPresents")) is not None]
    shown = [row for row in rows if row["Dropped"] == "0"]
    displayed = [v for row in shown[1:] if (v := positive(row, "msBetweenDisplayChange")) is not None]
    missed_refresh = sum(v > 1.5 * budget for v in displayed)
    gpu_active = [v for row in rows if (v := positive(row, "msGPUActive")) is not None]
    return {
        "source": "PresentMon v1 metrics",
        "target_hz": target_hz,
        "frame_budget_ms": budget,
        "process_id": next(iter(sources))[0],
        "present_modes": sorted({row["PresentMode"] for row in rows}),
        "sync_intervals": sorted({row["SyncInterval"] for row in rows}),
        "rows": len(rows),
        "present_event_interval": interval_metrics(presented, budget),
        "display_interval": interval_metrics(displayed, budget),
        "display_intervals_over_one_and_half_periods": missed_refresh,
        "display_fraction_over_one_and_half_periods": missed_refresh / len(displayed) if displayed else None,
        "gpu_active": distribution(gpu_active),
        "gpu_active_missing": len(rows) - len(gpu_active),
        "displayed_events": len(shown),
        "discarded_events": sum(row["Dropped"] == "1" for row in rows),
        "unknown_display_status": sum(row["Dropped"] not in ("0", "1") for row in rows),
        "shown_without_valid_in_window_interval": len(shown) - len(displayed),
    }


def render_hitches(frames, budget_ms):
    hitches = []
    for prior, current in zip(frames, frames[1:]):
        render = int(prior["render_ns"])
        boundary = int(current["render_ns"])
        interval = (boundary - render) / NS_PER_MS
        if interval <= max(2 * budget_ms, 25):
            continue
        submit = int(prior["submit_ns"])
        swap_begin = int(prior["swap_begin_ns"]) if prior.get("swap_begin_ns") else None
        swap_return = int(prior["swap_return_ns"])
        next_begin = int(current["begin_ns"])
        hitches.append({
            "from_frame": int(prior["frame_id"]),
            "to_frame": int(current["frame_id"]),
            "begin_ns": render,
            "end_ns": boundary,
            "render_interval_ms": interval,
            "prior_render_submit_ms": (submit - render) / NS_PER_MS,
            "prior_gpu_submit_ms": None if swap_begin is None else (swap_begin - submit) / NS_PER_MS,
            "prior_swap_wait_ms": (swap_return - (submit if swap_begin is None else swap_begin)) / NS_PER_MS,
            "between_loops_ms": (next_begin - swap_return) / NS_PER_MS,
            "current_work_before_render_ms": (boundary - next_begin) / NS_PER_MS,
            "prior_gpu_elapsed_ms": int(prior["gpu_ns"]) / NS_PER_MS if prior["gpu_ns"] else None,
        })
    return sorted(hitches, key=lambda row: row["render_interval_ms"], reverse=True)


def summarize(path, target_hz, skip_seconds=0.0, duration_seconds=None, after_event=None):
    if not math.isfinite(target_hz) or target_hz <= 0:
        raise ValueError("Target Hz must be positive and finite")
    if not math.isfinite(skip_seconds) or skip_seconds < 0:
        raise ValueError("Skipped seconds must be non-negative and finite")
    if duration_seconds is not None and (not math.isfinite(duration_seconds) or duration_seconds <= 0):
        raise ValueError("Measurement duration must be positive and finite")

    capture = json.loads((path / "capture.json").read_text(encoding="utf-8"))
    if capture["schema"] != 1 or capture["time_unit"] != "ns":
        raise ValueError("Unsupported capture schema or clock unit")
    with (path / "frames.csv").open(encoding="utf-8", newline="") as stream:
        all_frames = list(csv.DictReader(stream))
    with (path / "spans.csv").open(encoding="utf-8", newline="") as stream:
        spans = list(csv.DictReader(stream))
    ticks = []
    if "world_ticks" in capture:
        with (path / "worlds.csv").open(encoding="utf-8", newline="") as stream:
            ticks = list(csv.DictReader(stream))
    transfers = []
    if "tcp_transfers" in capture:
        with (path / "connections.csv").open(encoding="utf-8", newline="") as stream:
            transfers = list(csv.DictReader(stream))
    if len(all_frames) != capture["frames"] or len(spans) != capture["spans"]:
        raise ValueError("Capture is incomplete")
    if len(ticks) != capture.get("world_ticks", 0):
        raise ValueError("World tick capture is incomplete")
    if len(transfers) != capture.get("tcp_transfers", 0):
        raise ValueError("TCP capture is incomplete")

    if all_frames:
        origin = int(all_frames[0]["begin_ns"])
    else:
        begins = [int(row["begin_ns"]) for group in (spans, ticks) for row in group]
        begins.extend(int(row["time_ns"]) for row in transfers)
        origin = min(begins, default=0)
    if after_event:
        events = [int(row["begin_ns"]) for row in spans if row["name"] == after_event]
        if len(events) != 1:
            raise ValueError(f"Expected exactly one capture event named {after_event}")
        origin = events[0]
    start = origin + round(skip_seconds * 1_000_000_000)
    end = start + round(duration_seconds * 1_000_000_000) if duration_seconds is not None else math.inf
    frames = [row for row in all_frames if start <= int(row["begin_ns"]) < end]
    frame_phases = defaultdict(list)
    for row in frames:
        begin, update, render, submit, swap_return = (
            int(row[key]) for key in ("begin_ns", "update_ns", "render_ns", "submit_ns", "swap_return_ns")
        )
        have_swap_begin = bool(row.get("swap_begin_ns"))
        swap_begin = int(row["swap_begin_ns"]) if have_swap_begin else submit
        stamps = [begin, update, render, submit, swap_begin, swap_return]
        if stamps != sorted(stamps):
            raise ValueError(f"Inconsistent timestamps for frame {row['frame_id']}")
        frame_phases["input_services"].append((update - begin) / NS_PER_MS)
        frame_phases["update"].append((render - update) / NS_PER_MS)
        frame_phases["render_submit"].append((submit - render) / NS_PER_MS)
        if have_swap_begin:
            frame_phases["gpu_submit"].append((swap_begin - submit) / NS_PER_MS)
        frame_phases["swap"].append((swap_return - swap_begin) / NS_PER_MS)
        frame_phases["begin_to_submit"].append((submit - begin) / NS_PER_MS)

    groups = defaultdict(list)
    for row in spans:
        begin = int(row["begin_ns"])
        finish = int(row["end_ns"])
        if finish < begin:
            raise ValueError(f"Negative span duration for {row['name']}")
        if start <= begin <= finish < end:
            groups[row["name"]].append((finish - begin) / NS_PER_MS)

    gpu_times = [int(row["gpu_ns"]) / NS_PER_MS for row in frames if row["gpu_ns"]]
    render_counters = {}
    for field in ("texture_upload_bytes", "texture_upload_redefinitions",
                  "atlas_subimage_calls", "renderer_draw_calls", "texture_subimage_updates"):
        values = [int(row[field]) for row in frames if row.get(field) not in (None, "")]
        render_counters[field] = {"total": sum(values), "max_per_frame": max(values)} if values else None
    budget = 1000 / target_hz
    dropped_ticks = capture.get("dropped_world_ticks", 0)
    dropped_transfers = capture.get("dropped_tcp_transfers", 0)
    complete = not (capture["dropped_frames"] or capture["dropped_spans"] or dropped_ticks or dropped_transfers)
    worlds = defaultdict(list)
    for row in ticks:
        if start <= int(row["begin_ns"]) < end:
            worlds[row["world_session_id"]].append(row)
    connections = defaultdict(lambda: {"rx_wire_bytes": 0, "tx_wire_bytes": 0,
                                       "rx_longest_gap": None, "tx_longest_gap": None,
                                       "max_buffered_bytes": 0, "transfer_samples": 0})
    last_transfer = {}
    for row in transfers:
        timestamp = int(row["time_ns"])
        if not start <= timestamp < end:
            continue
        connection, direction = row["connection_id"], row["direction"]
        record = connections[connection]
        record[f"{direction}_wire_bytes"] += int(row["wire_bytes"])
        record["max_buffered_bytes"] = max(record["max_buffered_bytes"], int(row["buffered_bytes"]))
        record["transfer_samples"] += 1
        previous = last_transfer.get((connection, direction))
        if previous is not None:
            duration = (timestamp - previous) / NS_PER_MS
            field = f"{direction}_longest_gap"
            if record[field] is None or record[field]["duration_ms"] < duration:
                record[field] = {"duration_ms": duration, "begin_ns": previous, "end_ns": timestamp}
        last_transfer[connection, direction] = timestamp
    hitches = render_hitches(frames, budget)
    return {
        "clock_domain": capture["clock_domain"],
        "target_hz": target_hz,
        "frame_budget_ms": budget,
        "skip_seconds": skip_seconds,
        "window_anchor_event": after_event,
        "requested_measurement_seconds": duration_seconds,
        "render_covers_requested_window": (
            int(all_frames[-1]["render_ns"]) >= end if duration_seconds is not None and all_frames else None
        ),
        "captured_frames_in_window": len(frames),
        "client_update_steps": sum(int(row["update_count"]) for row in frames),
        "capture_complete": complete,
        "dropped_frames": capture["dropped_frames"],
        "dropped_spans": capture["dropped_spans"],
        "dropped_world_ticks": dropped_ticks,
        "dropped_tcp_transfers": dropped_transfers,
        "render_interval": frame_intervals([int(row["render_ns"]) for row in frames], budget),
        "present_submit_interval": frame_intervals([int(row["submit_ns"]) for row in frames], budget),
        "longest_render_hitches": hitches[:10],
        "render_hitches_over_100_ms": [hitch for hitch in hitches if hitch["render_interval_ms"] > 100],
        "display_interval": None,
        "display_reason": capture["display_reason"],
        "gpu_frame": distribution(gpu_times),
        "gpu_missing_frames": len(frames) - len(gpu_times),
        "gpu_missing_reason": capture["gpu_missing_reason"] if len(gpu_times) < len(frames) else None,
        "render_counters": render_counters,
        "cpu_frame_phases": {name: distribution(times) for name, times in sorted(frame_phases.items())},
        "swap_scope": ("swap_window_only" if "gpu_submit" in frame_phases else
                       "gpu_submit_and_swap_window" if frames else None),
        "spans": {name: distribution(times) for name, times in sorted(groups.items())},
        "worlds": {
            world: {
                "tick_cost": distribution([int(row["cost_ns"]) / NS_PER_MS for row in records]),
                "tick_debt": distribution([float(row["debt_ms"]) for row in records]),
                "effective_fidelity": sorted({int(row["fidelity"]) for row in records}),
            } for world, records in sorted(worlds.items())
        },
        "tcp_connections": dict(connections),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--target-hz", type=float, required=True)
    parser.add_argument("--skip-seconds", type=float, default=0)
    parser.add_argument("--duration-seconds", type=float)
    parser.add_argument("--after-event", help="Anchor the window to one named engine span")
    parser.add_argument("--presentmon-v1", action="store_true",
                        help="Read an already trimmed PresentMon v1 CSV")
    args = parser.parse_args()
    try:
        if args.presentmon_v1:
            if args.skip_seconds or args.duration_seconds is not None or args.after_event:
                parser.error("Trim PresentMon CSV separately before summarizing")
            result = presentmon(args.capture, args.target_hz)
        else:
            result = summarize(args.capture, args.target_hz, args.skip_seconds, args.duration_seconds, args.after_event)
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError) as error:
        parser.error(str(error))
