"""Generate development-only Phase 0 quest fixtures for a disposable player save."""

import argparse
import json
from pathlib import Path

from fixture import write_json


PLAYER_SCRIPT = """
local history = @HISTORY@
local active = @ACTIVE@
local finished = 0
local ready = false

function update()
  if ready then return end
  for i = 1, 8 do
    if finished == history + active then
      ready = true
      player.setProperty("openStarboundPerformanceFixtureReady", true)
      sb.logInfo("[perf-fixture] ready history=%s active=%s", history, active)
      return
    end
    local index = finished + 1
    local complete = index <= history
    local kind = complete and "history" or "active"
    local id = "openstarbound-perf-" .. kind .. "-" .. index
    local valid = complete and player.hasCompletedQuest or player.hasActiveQuest
    if valid(id) then
      finished = index
    elseif player.hasQuest(id) then
      return
    else
      local q = { questId = id, templateId = "openstarbound-perf-" .. kind,
                  parameters = {}, seed = index }
      if not player.canStartQuest(q) then
        error("[perf-fixture] cannot start " .. id)
      end
      player.startQuest(q)
      -- The actual quest VM has to perform the next state transition.
      return
    end
  end
end
"""

MOVEMENT_SCHEDULE = {
    "clock_domain": "player_script_update",
    "script_update_delta": 1,
    "settling_ticks": 60,
    "period_ticks": 240,
    "right_ticks": 20,
    "left_ticks": 20,
    "reset_position_each_cycle": True,
}

MOVEMENT_REPLAY = """
local anchor
local destination = @WORLD@
local requestedWarp = false
local groundedTicks = 0
local tick = 0
local cycles = 0
local minX
local maxX

function init()
  script.setUpdateDelta(@DELTA@)
end

function update()
  if not player.introComplete() or not player.getProperty("openStarboundPerformanceFixtureReady", false) then
    return
  end
  if destination and player.worldId() ~= destination then
    if not requestedWarp then
      requestedWarp = true
      player.warp(destination)
    end
    return
  end
  if destination and not world.terrestrial() then return end
  if not anchor then
    if mcontroller.onGround() then
      groundedTicks = groundedTicks + 1
    else
      groundedTicks = 0
    end
    if groundedTicks < @SETTLE@ then return end
    anchor = {mcontroller.xPosition(), mcontroller.yPosition()}
    minX = anchor[1]
    maxX = anchor[1]
    sb.logInfo("[perf-fixture] replay anchor=%s,%s", anchor[1], anchor[2])
  end
  if tick == 0 then
    mcontroller.setPosition(anchor)
    mcontroller.setVelocity({0, 0})
  end
  if tick < @RIGHT_END@ then
    mcontroller.controlMove(1, false)
  elseif tick < @LEFT_END@ then
    mcontroller.controlMove(-1, false)
  end
  minX = math.min(minX, mcontroller.xPosition())
  maxX = math.max(maxX, mcontroller.xPosition())
  tick = (tick + 1) % @PERIOD@
  if tick == 0 then
    cycles = cycles + 1
    if cycles == 1 or cycles % 15 == 0 then
      sb.logInfo("[perf-fixture] replay cycles=%s xRange=%s", cycles, maxX - minX)
    end
  end
end
"""

IMGUI_REPLAY = """
local updates = 0
local value = 0
local activations = 0
local previousInput = ""

function init()
  script.setUpdateDelta(1)
end

local function widgetPosition(name)
  if updates ~= 0 then return end
  local x0, y0 = imgui.GetItemRectMin()
  local x1, y1 = imgui.GetItemRectMax()
  sb.logInfo("[phase2-imgui] widget=%s center=%s,%s", name, (x0 + x1) / 2, (y0 + y1) / 2)
end

function update()
  imgui.SetNextWindowPos(20, 20, 1)
  imgui.SetNextWindowSize(360, 150, 1)
  local visible = imgui.Begin("Phase 2 UI fixture", true, 32)
  if visible then
    imgui.TextUnformatted("日本語入力の検証用 UI")
    local changed, nextValue = imgui.DragFloat("Drag", value, 1, 0, 100, "%.0f")
    widgetPosition("drag")
    if changed then
      value = nextValue
      sb.logInfo("[phase2-imgui] drag=%s", value)
    end
    if imgui.Button("Activate") then
      activations = activations + 1
      sb.logInfo("[phase2-imgui] activations=%s", activations)
    end
    widgetPosition("button")
  end
  imgui.End()
  if updates == 60 then
    local text = "固定更新テスト"
    local saved = chat.input()
    chat.setInput(text, true)
    local received = chat.input()
    chat.setInput(saved, true)
    assert(received == text, "Japanese chat input did not round-trip")
    sb.logInfo("[phase2-imgui] chat model=%s", received)
  end
  local input = chat.input()
  if input ~= previousInput and input:find("固定", 1, true) then
    sb.logInfo("[phase2-imgui] chat=%s", input)
  end
  previousInput = input
  updates = updates + 1
  if updates == 1 or updates % 600 == 0 then
    sb.logInfo("[phase2-imgui] updates=%s", updates)
  end
end
"""


MARKER_SCRIPT = """
function init()
  quest.setParameter("target", {type = "item", item = config.getParameter("markerItem", "dirtmaterial")})
  quest.setIndicators({"target"})
end
"""


INDEX_TEST_SCRIPT = """
function init()
  message.setHandler("phase1-index", function()
    player.setProperty("phase1-message-" .. quest.questId(), true)
    return quest.questId()
  end)
  message.setHandler("phase1-index-grow", function()
    local key = "phase1-grow-" .. quest.questId()
    player.setProperty(key, player.getProperty(key, 0) + 1)
    local addedId = "phase1-added-during-dispatch"
    if not player.hasQuest(addedId) then
      player.startQuest({questId = "phase1-complete-during-dispatch",
                        templateId = "openstarbound-perf-index-immediate", parameters = {}, seed = 1})
      player.startQuest({questId = addedId, templateId = "openstarbound-perf-index-visible",
                        parameters = {}, seed = 1})
    end
    return quest.questId()
  end)
  setMarker(true)
end

function setMarker(enabled)
  quest.setParameter("target", {type = "item", item = "cobblestonematerial"})
  quest.setIndicators(enabled and {"target"} or {})
end

function questStart()
  if config.getParameter("completeOnStart", false) then
    quest.complete()
  end
end

function questComplete()
  player.setProperty("phase1-complete-" .. quest.questId(), true)
end

function questFail(abandoned)
  player.setProperty("phase1-failed-" .. quest.questId(), not abandoned)
end
"""


def generate(output, history, active, movement_replay=False, markers=False, index_tests=False, imgui_replay=False,
             movement_world=None):
    output.mkdir(parents=True, exist_ok=False)
    write_json(output / "_metadata", {
        "name": "OpenStarboundPerformanceQuestFixture",
        "friendlyName": "OpenStarbound Phase 0 Quest Fixture",
        "version": "1",
        "requires": ["opensb_base"],
    })
    assets = output / "perf_fixture"
    assets.mkdir()
    scripts = {"OpenStarboundPerformanceFixture": "/perf_fixture/player.lua"}
    if movement_replay:
        scripts["OpenStarboundPerformanceReplay"] = "/perf_fixture/replay.lua"
        schedule = dict(MOVEMENT_SCHEDULE)
        if movement_world:
            schedule["world_id"] = movement_world
        replay = (MOVEMENT_REPLAY.replace("@DELTA@", str(schedule["script_update_delta"]))
                  .replace("@SETTLE@", str(schedule["settling_ticks"]))
                  .replace("@WORLD@", json.dumps(movement_world) if movement_world else "nil")
                  .replace("@RIGHT_END@", str(schedule["right_ticks"]))
                  .replace("@LEFT_END@", str(schedule["right_ticks"] + schedule["left_ticks"]))
                  .replace("@PERIOD@", str(schedule["period_ticks"])))
        (assets / "replay.lua").write_text(replay, encoding="utf-8")
        write_json(assets / "replay.config", schedule)
    if imgui_replay:
        write_json(output / "client.config.patch", {
            "universeScriptContexts": {"Phase2ImGuiReplay": ["/perf_fixture/imgui.lua"]},
        })
        (assets / "imgui.lua").write_text(IMGUI_REPLAY, encoding="utf-8")
    write_json(output / "player.config.patch", {"genericScriptContexts": scripts})
    write_json(assets / "counts.config", {"history": history, "active": active, "markers": markers})
    (assets / "player.lua").write_text(
        PLAYER_SCRIPT.replace("@HISTORY@", str(history)).replace("@ACTIVE@", str(active)),
        encoding="utf-8",
    )
    for kind in ("history", "active"):
        template = {
            "id": f"openstarbound-perf-{kind}",
            "title": f"Benchmark {kind}",
            "text": "Generated workload for Phase 0 measurement.",
            "showAcceptDialog": False,
            "showCompleteDialog": False,
            "showFailDialog": False,
            "ephemeral": False,
        }
        if kind == "history":
            template.update({"updateDelta": 1, "script": "/perf_fixture/complete.lua"})
        elif markers:
            template["script"] = "/perf_fixture/marker.lua"
        write_json(assets / f"{kind}.questtemplate", template)
    (assets / "complete.lua").write_text("function update() quest.complete() end\n", encoding="utf-8")
    (assets / "marker.lua").write_text(MARKER_SCRIPT, encoding="utf-8")
    write_json(assets / "offer.questtemplate", {
        "id": "openstarbound-perf-offer",
        "title": "Benchmark offer",
        "text": "Generated quest for Phase 0 state validation.",
        "showAcceptDialog": True,
        "showCompleteDialog": False,
        "showFailDialog": False,
        "ephemeral": False,
        "script": "/perf_fixture/marker.lua",
        "scriptConfig": {"markerItem": "cobblestonematerial"},
    })
    if index_tests:
        (assets / "index.lua").write_text(INDEX_TEST_SCRIPT, encoding="utf-8")
        write_json(assets / "index-immediate.questtemplate", {
            "id": "openstarbound-perf-index-immediate",
            "title": "Benchmark immediate main quest",
            "text": "Complete a main quest during message dispatch and select a new tracked quest.",
            "mainQuest": True,
            "showAcceptDialog": False,
            "showCompleteDialog": False,
            "scriptConfig": {"completeOnStart": True},
            "script": "/perf_fixture/index.lua",
        })
        for name, show_in_log in (("index-visible", True), ("index-hidden", False)):
            write_json(assets / f"{name}.questtemplate", {
                "id": f"openstarbound-perf-{name}",
                "title": f"Benchmark {name}",
                "text": "Generated quest for Phase 1 index validation.",
                "showAcceptDialog": False,
                "showCompleteDialog": True,
                "showFailDialog": True,
                "showInLog": show_in_log,
                "hideCrossServer": True,
                "ephemeral": True,
                "moneyRange": [7, 7],
                "rewards": [[{"name": "dirtmaterial", "count": 3}]],
                "script": "/perf_fixture/index.lua",
            })


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--history", type=int, required=True, choices=(0, 100, 1000, 5000))
    parser.add_argument("--active", type=int, required=True, choices=(0, 20, 100))
    parser.add_argument("--movement-replay", action="store_true")
    parser.add_argument("--movement-world", help="Warp to this terrestrial world before recording the anchor")
    parser.add_argument("--imgui-replay", action="store_true")
    parser.add_argument("--markers", action="store_true")
    parser.add_argument("--index-tests", action="store_true")
    args = parser.parse_args()
    generate(args.output, args.history, args.active, args.movement_replay or bool(args.movement_world),
             args.markers, args.index_tests, args.imgui_replay, args.movement_world)
