"""Generate a fixed Lua/JSON or Drawable workload for a private benchmark run."""

import argparse
from pathlib import Path

from fixture import write_json


JSON_SCRIPT = """
local key = "phase1ConversionFixture"
local ticks = 0

function init()
  local values = jarray()
  for i = 1, 48 do
    values[i] = {index = i, text = "雪", flags = {true, false}, amount = 1.25}
  end
  player.setProperty(key, values)
  script.setUpdateDelta(1)
end

function update()
  for i = 1, 16 do
    player.setProperty(key, player.getProperty(key))
  end
  ticks = ticks + 1
  if ticks == 60 then
    local values = player.getProperty(key)
    assert(#values == 48 and values[48].index == 48 and values[48].text == "雪")
    assert(values[48].flags[2] == false and values[48].amount == 1.25)
    sb.logInfo("[phase1-interop] json 60 updates verified")
  end
end
"""

DRAWABLE_SCRIPT = """
local drawables = {}
local ticks = 0

function init()
  for i = 1, 256 do
    drawables[i] = {image = "/interface/cursor/pointer.png?flipx?replace;ffffff=cccccc", position = {0, 0}}
  end
  script.setUpdateDelta(1)
end

function update()
  -- The synthetic part has no renderer consumer. This exercises ingestion only.
  animator.setPartDrawables("phase1ConversionFixture", drawables)
  ticks = ticks + 1
  if ticks == 60 then sb.logInfo("[phase1-interop] drawable 60 updates verified") end
end
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("case", choices=("json", "drawable"))
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    write_json(args.output / "_metadata", {"name": "Phase1InteropFixture", "requires": ["opensb_base"]})
    write_json(args.output / "player.config.patch", {"genericScriptContexts": {"Phase1Interop": "/phase1interop.lua"}})
    script = JSON_SCRIPT if args.case == "json" else DRAWABLE_SCRIPT
    (args.output / "phase1interop.lua").write_text(script, encoding="utf-8")


if __name__ == "__main__":
    main()
