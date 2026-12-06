"""Add a fixed one-way delay between a local game client and dedicated server."""

import argparse
import asyncio
import json
from pathlib import Path
from time import perf_counter_ns


NS = 1_000_000_000


async def wait_until(deadline):
    while (remaining := deadline - perf_counter_ns()) > 0:
        await asyncio.sleep(remaining / NS)


async def relay(reader, writer, delay, pause, metrics):
    pending = asyncio.Queue(maxsize=64)

    async def receive():
        while data := await reader.read(16384):
            arrived = perf_counter_ns()
            await pending.put((arrived, data))
            metrics["peak_pending_chunks"] = max(metrics["peak_pending_chunks"], pending.qsize())
        await pending.put(None)

    async def send():
        while entry := await pending.get():
            arrived, data = entry
            due = arrived + delay
            paused = False
            if pause and pause[0] <= due < pause[1]:
                due = pause[1]
                paused = True
            await wait_until(due)
            sent = perf_counter_ns()
            # A wake-up scheduled before the pause can still land inside it.
            while pause and pause[0] <= sent < pause[1]:
                await wait_until(pause[1])
                sent = perf_counter_ns()
                paused = True
            metrics["paused_chunks"] += paused
            if pause:
                if sent < pause[0]:
                    metrics["last_write_before_pause_ns"] = sent
                elif sent >= pause[1] and metrics["first_write_after_pause_ns"] is None:
                    metrics["first_write_after_pause_ns"] = sent
                elif sent < pause[1]:
                    metrics["writes_during_pause"] += 1
            queued = sent - arrived
            writer.write(data)
            await writer.drain()
            metrics["bytes"] += len(data)
            metrics["chunks"] += 1
            metrics["max_queue_ms"] = max(metrics["max_queue_ms"], queued / 1_000_000)
        if writer.can_write_eof():
            writer.write_eof()

    async with asyncio.TaskGroup() as tasks:
        tasks.create_task(receive())
        tasks.create_task(send())


async def run(args):
    directions = {
        name: {"bytes": 0, "chunks": 0, "max_queue_ms": 0, "peak_pending_chunks": 0, "paused_chunks": 0,
               "last_write_before_pause_ns": None, "first_write_after_pause_ns": None, "writes_during_pause": 0}
        for name in ("client_to_server", "server_to_client")
    }
    active = set()
    errors = []
    delay = args.one_way_ms * 1_000_000
    pause = None

    async def connection(client_in, client_out):
        task = asyncio.current_task()
        active.add(task)
        server_out = None
        try:
            server_in, server_out = await asyncio.open_connection("127.0.0.1", args.upstream_port)
            async with asyncio.TaskGroup() as tasks:
                tasks.create_task(relay(client_in, server_out, delay, pause, directions["client_to_server"]))
                tasks.create_task(relay(server_in, client_out, delay, pause, directions["server_to_client"]))
        except* OSError as error:
            errors.append(str(error))
        finally:
            for writer in (client_out, server_out):
                if writer is not None:
                    writer.close()
            active.discard(task)

    server = await asyncio.start_server(connection, "127.0.0.1", args.listen_port)
    async with server:
        if args.pause_ms:
            start = perf_counter_ns() + args.pause_at * NS
            pause = (start, start + args.pause_ms * 1_000_000)
        if args.ready_file:
            with args.ready_file.open("x", encoding="utf-8") as ready:
                ready.write(f"127.0.0.1:{args.listen_port}\n")
        print(f"Listening on 127.0.0.1:{args.listen_port}", flush=True)
        await asyncio.sleep(args.seconds)
    unfinished = len(active)
    for task in tuple(active):
        task.cancel()
    await asyncio.gather(*tuple(active), return_exceptions=True)
    return {"one_way_ms": args.one_way_ms, "pause_at_seconds": args.pause_at,
            "pause_ms": args.pause_ms, "directions": directions,
            "pause_window_clock": "perf_counter_ns", "pause_window_ns": list(pause) if pause else None,
            "unfinished_connections": unfinished, "errors": errors}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--listen-port", type=int, required=True)
    parser.add_argument("--upstream-port", type=int, required=True)
    parser.add_argument("--one-way-ms", type=int, required=True)
    parser.add_argument("--seconds", type=int, required=True)
    parser.add_argument("--pause-at", type=int, default=0)
    parser.add_argument("--pause-ms", type=int, default=0)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--ready-file", type=Path)
    args = parser.parse_args()
    if args.listen_port == args.upstream_port or not all(0 < p <= 65535 for p in (args.listen_port, args.upstream_port)):
        parser.error("Use different, valid loopback ports")
    if args.one_way_ms < 0 or args.seconds <= 0:
        parser.error("Use a non-negative delay and a positive capture duration")
    if min(args.pause_at, args.pause_ms) < 0 or args.pause_at * 1000 + args.pause_ms > args.seconds * 1000:
        parser.error("The relay pause must fit within the capture")
    with args.report.open("x", encoding="utf-8") as output:
        result = asyncio.run(run(args))
        json.dump(result, output, indent=2)
        output.write("\n")
    raise SystemExit(1 if result["errors"] or result["unfinished_connections"] else 0)
