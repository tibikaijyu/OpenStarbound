# Phase 0 benchmarks

The plan pins `bf99d5bfa6d6403a2f81b20161a7da1ce7324087` and compares it with release `v0.1.15.1` (`e604e078e89310f1212dd20f5cd01bd59d25300b`). Build the unmodified checkout and the instrumented checkout in their own trees. On Windows, run the following from each tree's `source/` directory in the x64 developer environment.

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
```

## Clang optimization builds

The default values are `STAR_ENABLE_THINLTO=OFF` and `STAR_PGO_MODE=OFF`. Set
`STAR_ENABLE_THINLTO=ON` to request ThinLTO after CMake verifies the compiler and linker. Set
`STAR_PGO_MODE=GENERATE` to build executables that collect IR profiles. Run
representative client and dedicated-server workloads and shut down normally.
Set `LLVM_PROFILE_FILE` for each process tree to a role-specific path that
includes `%m` and `%p` so the raw profiles remain distinct.

Merge each role's raw profiles with the same LLVM installation used to build
the executables. For example, `llvm-profdata merge -o client.profdata <raw-files>`.
Configure separate client and dedicated-server build directories with
`STAR_PGO_MODE=USE` and `STAR_PGO_PROFILE` set to the matching indexed
profile. Build `starbound` from the client tree and `starbound_server` from
the dedicated-server tree. To include ThinLTO, set
`STAR_ENABLE_THINLTO=ON` in both. Windows builds keep the Lua API error
boundary in `lua/lapi.c` outside ThinLTO to preserve stack unwinding. Use a separate
`CMAKE_RUNTIME_OUTPUT_DIRECTORY` for each variant.

Keep the source revision, Clang version, optimization flags, fixture inputs and
profile checksum with the build receipt. Regenerate the profile after changing
the source, compiler or workload. Compare the optimized executables with the
ordinary build on fixtures absent from training. Measure the instrumented
executables separately to validate profile collection.

On the Windows alternate test machine, the combined build reduced the median
engine render interval P99 from 5.85 to 5.42 ms across five pairs at a 240 FPS
cap. With fixed VSync on 59.997 Hz output, the median OS display interval P99
increased from 34.05 to 38.43 ms across five pairs. Both comparisons used the same
four physical cores. Compatibility-hardware validation remains pending, and
these compiler options remain opt-in.

## Prepare a run

Use Python 3.11 or newer. Pass the licensed `packed.pak`, the `opensb.pak` for the matching executable, and a new run directory. Supply one `--mod` per input for M1 or M2. The script stores MOD copies in the run directory and records each input hash. Use `--seed-storage` with an offline copy of a disposable checkpoint. Each run has its own storage and log directories. The boot and runtime configs both disable Workshop auto-discovery.

```powershell
python scripts/performance/fixture.py <new-directory> --binary <starbound.exe> `
  --revision <40-character-sha> --profile M0 --scenario B00 `
  --asset <packed.pak> --asset <opensb.pak> --target-hz 60 --telemetry
```

From the executable's working directory, launch it with `-bootconfig <absolute-run-directory>/sbinit.config`. Use `--telemetry` for the instrumented build. When running a staged dedicated server, `server_smoke.py <run-directory>` verifies its loopback listen log and graceful exit. A normal shutdown writes the telemetry files. `observe_launch.py <run-directory> client` checks the actual revision, asset set and load order, and Workshop setting. Use `server` for dedicated runs. The game's MOD priorities can reorder assets, so compare the observed order across runs.

For an automatic Windows run, stage one saved player with `--seed-storage` and use `--autojoin singleplayer` for the instrumented build. Use `--autojoin loopback` with the port of a separate staged dedicated server. Then call `run_client.ps1 -Run <run>`. The runner waits for the world-entry marker, applies the warmup and measurement durations, and requests a graceful shutdown. It records private and working-set memory during run windows without PresentMon. Use `-PresentMon <PresentMon.exe>` to record OS display events for the selected PID.

On Windows, pass `--affinity-mask <hex-mask>` to `server_smoke.py` to set and verify the staged server's affinity at launch. With a positive `--hold-seconds`, `--stop-file <path>` lets a coordinating script request a graceful shutdown before the time limit.

To add fixed delay in a dedicated-server test, use different loopback ports for the server and `loopback_delay.py`, and set the client's port to the relay. The relay preserves stream order, applies the configured delay in each direction and saves observed queue and byte totals. `--pause-at` and `--pause-ms` add a transient break in forwarding. Its traffic stays on loopback. The report includes the pause and the neighboring writes in `perf_counter_ns`. On Windows this allows comparison with the game's QPC-based telemetry.

## Quest fixture

Use a fresh disposable character for each load tier. Generate fixture source with the following command and pass its directory as an M1 MOD.

```powershell
python scripts/performance/quest_fixture.py <new-mod-directory> --history 100 --active 20
```

History counts are 0, 100, 1000 and 5000. Active counts are 0, 20 and 100. Progress is driven by the real `player.startQuest` API and a quest update script that calls `quest.complete`. The player script logs `[perf-fixture] ready` after checking every generated quest. Save and exit after this marker. Use a fresh copy of that checkpoint for each run. For B06 keep the active count constant. For B07 keep history constant and use `--markers` to give the active quests an item indicator. The headless trace runs the same matching and nonmatching queries on both marker variants. Use `--gtest_filter=PerformanceQuestFixture.QuestLifecycle` with the generated MOD to exercise offer, explicit tracking, failure, reoffer, completion and the `customIndicator` result.

Alternatively, stage a disposable M1 run for the `game_tests` executable and call it with its boot config and `--gtest_filter=PerformanceQuestFixture.SaveCheckpoint`. The game test environment clears its own player and universe directories at startup. Give it a fresh test directory. On success, pass `<test-run>/storage/phase0-quest-checkpoint` as `--seed-storage` when staging the client runs.

For a checkpoint without fixture quests, stage an M0 run for `game_tests` with `--export-base-checkpoint`. Run the `PerformanceQuestFixture.ExportBaseCheckpoint` filter against that boot config. Use the resulting `storage/phase0-base-checkpoint` directory as the starting save for M0 or M2.

For fixed-tick movement, generate M1 with `--movement-replay` and stage it on a base checkpoint with the intro complete. Pass its `perf_fixture/replay.config` as `--input-schedule`. The script repeats the same right and left input, resets to the starting point at each cycle, and logs the cycle count and observed horizontal range. Use those observations to verify motion and completion.

Generate M1 with `--index-tests` for `PerformanceQuestFixture.QuestIndexTracksLiveState`. It checks journal filtering, world tracking, message order, mutable markers, dismissed quest dialogs and a saved-state reload. `interop_fixture.py <new-mod-directory> json` exercises the player property conversion with a fixed array. Use `drawable` as the second argument to exercise repeated asset-path conversion. The drawable fixture uses an unrendered animator part and records when the workload has completed 60 updates.

## Texture upload verification

Build `renderer_upload_test` explicitly from a GUI-enabled build with `BUILD_TESTING`. The program starts a hidden OpenGL context and reads back texture data after a full allocation, a format or size change, row updates and repeated input. Its exit status reports whether every readback matched. For an in-world comparison, use the same save and rendering settings and vary only `reuseTextureStorage` in `/rendering/opengl.config`. The default is enabled. The texture byte count covers the application upload calls and the separate counters record image redefinitions, dynamic subimage updates and atlas updates.

## Collect and summarize

The runtime setting `performanceTelemetry` enables collection under `storage/performance/`. The setting defaults to off. Use fresh run storage if the directory already exists. The client records process-local steady-clock nanoseconds for loop, update, render, swap submission and return. Frame tick IDs count application update calls. OpenGL timer samples arrive from a deferred query ring, and unsupported or pending samples have an empty field. Texture bytes cover the pixel data passed by the OpenStarbound texture and atlas upload functions. Draw counts cover calls from the built-in world renderer. The spans file contains timings for client update, quest, Lua GC, tile setup, lighting wait, network encode/decode and saves. `worlds.csv` records world loop iterations, update cost, the scheduler's debt estimate, and effective fidelity. `connections.csv` records TCP payload bytes transferred through the socket and the size of the application buffers. Thread, world and connection identifiers are process-local. Covered spans can overlap, so summing them may count the same time multiple times.

```powershell
python scripts/performance/summarize.py <run>/storage/performance --target-hz 60 `
  --after-event event.world.ready --skip-seconds 120 --duration-seconds 600
python scripts/performance/summarize.py <capture.csv> --target-hz 60 --presentmon-v1
```

In client frame records, `submit_ns` marks the completion of the render stage before any frame fence is issued. `swap_begin_ns` marks the call to `SDL_GL_SwapWindow`, and `swap_return_ns` marks its return. The summarizer reports the fence submission and the swap window separately. In older captures without `swap_begin_ns`, its swap timing covers both operations.

The engine capture has one bounded buffer per record type. Use a shorter capture if a buffer fills. Use a clean exit and keep `capture.json` with the CSVs. For the PresentMon path, capture one process with `--v1_metrics --no_track_input` and trim the CSV to the intended window and swap chain. Report the display mode and missing or discarded events. Evaluate the display gate using OS display events.

## Independent update and render rates

Set `performance.render.targetFps` in the client configuration to an integer from 1 to 240 to enable the fixed-update loop. The default of 0 selects the original loop. `updateRate` controls simulation, with 60 Hz as the default. `performance.render.unfocusedFps` limits background and minimized rendering to 30 FPS by default. Set `performance.render.interpolation` to `off` to display completed ticks directly. The `compatible` default interpolates the local visual pose when the render cap is higher than the update rate.

For a render-rate comparison on a 60 Hz monitor, stage each run with `--render-fps <cap> --no-vsync`. That measures generated frames, including zero-update frames. To compare on the monitor's fixed refresh, use `--vsync --no-adaptive-vsync`, then check the logged effective swap interval. `frames.csv` includes the active render cap, peak overdue update time between frames, missed render slots, GPU queue skips, and ImGui draw-list count. Update and client send/receive spans can be counted in `spans.csv` independently of the number of frames.

On Windows with fixed refresh and an active swap interval of 1, `performance.render.fixedVsyncPhaseAlignment` can defer rendering near the end of the display scan when the render cap nearly matches the refresh rate. Set it to `true` to opt in with VRR disabled. Use `--fixed-vsync-phase-alignment` for a benchmark fixture. Requested deferrals are recorded in `spans.csv` as `event.render.phase_deferral_requested`.

With independent rendering, `performance.render.presentDuringCatchup` can present a due frame before the last overdue update. Set it to `true` to opt in. The window must be visible, the effective swap interval must be 0, 1 or -1, and the GPU queue must have room without a synchronous fallback. The pending update keeps its deadline and runs on the next loop pass. If fixed VSync phase alignment defers the frame, the pending tick can run first. Use `--present-during-catchup` for a benchmark fixture and count `event.render.yielded_last_catchup_tick` in `spans.csv`.

Set `performance.render.tickPhaseAlignment` to `true` to move render deadlines half a render period away from the fixed tick deadlines. This applies when the window is visible, the effective swap interval is 0, and the active render cap is an integer multiple of the update rate with at least two render slots per tick. For example, 240 FPS at 60 updates per second uses a render offset of about 2.08 ms. Tick deadlines stay on the existing schedule. The default is `false`. Use `--tick-phase-alignment` in a benchmark fixture and check the `event.render.tick_phase_enabled` and `event.render.tick_phase_disabled` spans.

In the game, open **Options → Graphics** to set **Shared CPU Workers** from 0 to 16. Apply finishes admitted work before changing the shared pool, then saves `performance.cpu.workers`. The default is 0 for serial execution. This setting applies to the client process, including a game hosted from that client. Set `performance.cpu.workers` in the configuration of a standalone server.

Use **UI Size** on the same screen to select Auto or 1×–5×. Apply updates the interface immediately. The current window size can limit the effective scale so the settings remain reachable.

`--cpu-workers COUNT` records the worker setting in the benchmark fixture. The game log records the effective worker count, and `cpu.jobs.sector_batch` records each read-only sector traversal admitted to the pool. Benchmark both modes with the same process affinity, save and scene.

For independent rendering, `--tile-lookahead` extends the captured tile margin so that an upcoming chunk and its neighbors can be prepared before they enter view. Apply the same setting to both sides of a comparison. `--verify-tile-preparation` compares matching worker results with a serial preparation of the same snapshot. Use that option in a separate correctness run because it repeats CPU work. Compare `verify.tile.terrain_equal` and `verify.tile.liquid_equal` with the commit spans to see when the oracle executed.

For comparative runs, match the actual refresh, screen mode, zoom, fidelity, MOD order, world checkpoint and operation schedule. Run in alternating order at least five times per side. Use short, separately documented traces for detailed profiling. For classification, compare the late frame with overlapping work on its critical path and use external scheduler, GPU, network or storage evidence as needed. B00, B02, B06, B09, B10 and MP03 provide starting points.

### Phase 3 four-core comparison

The December 6, 2026 B02 traversal used a Xeon Gold 6136 restricted to one logical CPU on each of four physical cores on the same socket, a GTX 1080 Ti, and 59.997 Hz display output. Both settings used a 60 Hz simulation, a 240 FPS render cap, VSync off, zoom 1, tick phase alignment, and tile lookahead. Each side used the same binary and starting save. Five alternating pairs each measured 42 seconds after a 12-second warmup. Serial verification was disabled for the timing runs.

| Metric | Serial | Three workers |
| --- | ---: | ---: |
| Median of engine render interval P99 | 5.7887 ms | 5.7182 ms |
| Median mean engine render FPS | 238.85 | 238.83 |
| Median of tile setup P99 | 0.2546 ms | 0.2486 ms |
| Render intervals over 50 ms | 0 | 0 |
| Median of sampled peak private memory | 2,000.8 MiB | 1,996.1 MiB |

The parallel render P99 was lower in three of five pairs. All runs had 2,520 fixed updates and matching traversal checkpoints. Each parallel run committed 74 terrain and 74 liquid jobs. Separate correctness runs matched serial preparation across the world seam, terrain and liquid edits with world transitions, and asset reload. The bounded path query matched the synchronous query under 0, 1, and 3 workers. The default worker count remains 0. The acceptance test on H0 hardware is pending.

### Multiplayer performance settings

The four `performance.multiplayer` options default to `false`. Settings are read when the client connection, server, or world is created.

| Option | Effect |
| --- | --- |
| `connectionBudgets` | Gives each TCP, P2P, or local connection a bounded pump and moves server-side encoding to the connection worker. An explicitly configured server worker count takes precedence. |
| `shareSendPreparation` | Shares immutable preparations within a world tick. Interest and receiver-specific delta baselines are evaluated for each connection. |
| `boundedWorldStarts` | Uses one background world loader and defers new warp preparations when the tracked load queue reaches its limit. |
| `prepareSaves` | Prepares tile compression ahead of periodic saves with the shared CPU scheduler. Set `performance.cpu.workers` above 0 to run the preparation. The save uses a completed result only after checking the current serialized tile bytes. |

World storage keeps the previous committed B-tree blocks available for recovery until the next root is published. World files keep their allocated space when closed so later commits can reuse those blocks.

For a loopback A/B run, use copies of the same server world and client saves. Exercise a client remaining on a planet while a second client joins, warps, and reconnects. Set the server fidelity explicitly and confirm fixed updates and receive/send pumps from the capture. Compare server tick cost, debt, render intervals, and network counters over the same observer window. Collect image comparisons in separate runs.
