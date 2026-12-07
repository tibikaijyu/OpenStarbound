-- Repair references in the Workshop release. A mod that provides the original
-- asset or supplies its own replacement takes precedence.
local function repairEffect(effect, repairs)
  local path = "/stats/effects/" .. effect .. ".statuseffect"
  if not assets.exists(path) then
    return
  end

  local effectConfig = assets.json(path)
  local directory = path:match("^.*/")
  local patch = {}
  for field, repair in pairs(repairs) do
    local original, replacement = repair[1], repair[2]
    local current = field == "scripts" and effectConfig.scripts and effectConfig.scripts[1] or effectConfig[field]
    local originalPath = original:sub(1, 1) == "/" and original or directory .. original
    local replacementPath = replacement:sub(1, 1) == "/" and replacement or directory .. replacement
    if current == original and not assets.exists(originalPath) and assets.exists(replacementPath) then
      local pointer = field == "scripts" and "/scripts/0" or "/" .. field
      patch[#patch + 1] = {op = "replace", path = pointer, value = replacement}
    end
  end

  if #patch > 0 then
    local patchPath = "/opensb/compat/frackin-universe/" .. effect .. ".patch"
    assets.add(patchPath, sb.printJson(patch))
    assets.patch(path, patchPath)
  end
end

for _, effect in ipairs({"heatweathernew", "heatweathernew2"}) do
  repairEffect("fu_weathereffects/new/heat/" .. effect, {
    icon = {"/interface/statuses/heat.png", "/interface/statuses/fubiomeheat.png"}
  })
end
for _, effect in ipairs({"pandorasboxglitchtopglitched", "pandorasboxglitchtopglitched2"}) do
  repairEffect("pandorasbox/pandorasboxglitchtopglitch/" .. effect, {
    icon = {"/interface/statuses/pandorasboxglitched.png", "/interface/statuses/electric.png"}
  })
end
repairEffect("passive/underworlder", {
  icon = {"/interface/statuses/underworlder.png", "/interface/statuses/shadow.png"}
})
repairEffect("defenseboost/hylotlunderwater", {
  scripts = {"defenseboost.lua", "defenseboosthylotl.lua"}
})
repairEffect("fu_effects/bandage2/bandage2fu", {
  animationConfig = {"bandage.animation", "/stats/effects/heal/heal.animation"}
})
repairEffect("fu_effects/percenthealthboost/percenthealthboost5", {
  animationConfig = {"/stats/effects/fu_effects_narcotics/aetherdust.animation", "/stats/effects/fu_effects/narcotics/aetherdust.animation"}
})
repairEffect("fu_effects/resourcerestorepercentage/heal_90", {
  scripts = {"resourcerestorepercentage.luwa", "resourcerestorepercentage.lua"}
})
repairEffect("fu_weaponeffects/greataxebonus/greataxebonus", {
  scripts = {"greataxe.lua", "greataxebonus.lua"},
  animationConfig = {"greataxe.animation", "greataxebonus.animation"}
})

-- FU retains these effect IDs for old content and directs them to deprecated.lua.
for _, effect in ipairs({"energy_5", "energy_10", "energy_15", "energy_20", "energy_25", "energy_40", "energy_50",
    "energy_75", "energy_80", "energy_armor_1", "energy_armor_2", "energy_armor_3", "energy_armor_4",
    "energyrestorepercentage"}) do
  repairEffect("deprecated/" .. effect, {
    animationConfig = {"energyrestorepercentage.animation", "/stats/effects/energyregen/energyregen.animation"}
  })
end

-- These Workshop patches name assets that moved. Replay them only when the
-- original target is absent and the intended change is missing at the new path.
local sourcePaths = assets.sourcePaths()
local function redirectPatch(oldPath, newPath, needsPatch)
  if not assets.exists(oldPath) and assets.exists(oldPath .. ".patch") and assets.exists(newPath)
      and needsPatch(assets.json(newPath)) then
    -- Apply the original mod's operations before a translation at the same path.
    for _, sourcePath in ipairs(sourcePaths) do
      assets.patch(newPath, oldPath .. ".patch", sourcePath)
    end
  end
end

for _, object in ipairs({"floran/championspeardisplay", "floran/floranhunterpainting", "floran/ixolingpike",
    "glitch/glitchchess", "hylotl/pagodaaquarium"}) do
  local path = object .. "/" .. object:match("[^/]+$") .. ".object"
  redirectPatch("/objects/" .. path, "/objects/clues/" .. path, function(config)
    return config.slimepersonDescription == nil
  end)
end

local lockers = "/objects/protectorate/objects/protectoratelobbylockers"
redirectPatch(lockers .. "2/protectoratelobbylockers2.object", lockers .. "/protectoratelobbylockers2.object", function(config)
  return config.slimepersonDescription == nil and (not config.colonyTags or #config.colonyTags == 0)
end)
redirectPatch("/items/recipes/cookingtable1/mains/pineapplepizzaslice.recipe", "/recipes/cookingtable1/mains/pineapplepizzaslice.recipe", function(config)
  return config.input and config.input[3] and config.input[3].item == "rawbacon"
end)

local rpgMonsterScript = "/monsters/ivrpgmonster.lua"
if assets.exists(rpgMonsterScript) then
  local movedMonsters = {
    {"crawlers/triplodish/spiderwalker/spiderwalker2", "crawlers/triplodish/spiderwalker2/spiderwalker2"},
    {"crawlers/triplodish/spiderwalker/spiderwalker2pet", "crawlers/triplodish/spiderwalker2/spiderwalker2pet"},
    {"flyers/tentaclespawnerish/tentaclespawner2", "flyers/tentaclespawnerish/bloodbag/tentaclespawner2"},
    {"walkers/bunnything/bunnything", "walkers/bunnything/bunnything/bunnything"},
    {"walkers/fleshleechish/fleshleech2/fleshleech2", "walkers/fleshleech/fleshleech2"},
    {"walkers/zoro/zoro", "walkers/poptopish/slimetop/zoro"}
  }
  for _, paths in ipairs(movedMonsters) do
    redirectPatch("/monsters/" .. paths[1] .. ".monstertype", "/monsters/" .. paths[2] .. ".monstertype", function(config)
      local scripts = config.baseParameters and config.baseParameters.scripts
      if not scripts then
        return false
      end
      for _, script in ipairs(scripts) do
        if script == rpgMonsterScript then
          return false
        end
      end
      return true
    end)
  end
end

-- Precursor enemies and some robot hunting drops use FU pools shared with resource loot.
-- Wrap only monster drops so containers keep their existing contents.
if assets.exists("/treasure/experiencepool.treasurepools") then
  local function awardsExperience(tiers)
    for _, tier in ipairs(tiers) do
      for _, field in ipairs({"fill", "pool"}) do
        for _, entry in ipairs(tier[2][field] or {}) do
          local item = type(entry.item) == "table" and entry.item[1] or entry.item
          if entry.pool == "experienceorbpool" or item == "experienceorb" then
            return true
          end
        end
      end
    end
    return false
  end

  local originalPools = {
    fuprecursorResources = "/treasure/fuquesttreasure.treasurepools",
    furobotHuntingnoChassis = "/treasure/fftreasure.treasurepools",
    furobotTreasure = "/treasure/fftreasure.treasurepools"
  }
  local wrappers = {}
  local replacements = {}
  for original, path in pairs(originalPools) do
    if assets.exists(path) then
      local tiers = assets.json(path)[original]
      if tiers and not awardsExperience(tiers) then
        local name = "opensbPrecursorExperience_" .. original
        wrappers[name] = {{1, {allowDuplication = true,
          fill = {{pool = original}, {pool = "experienceorbpool"}}}}}
        replacements[original] = name
      end
    end
  end

  if next(wrappers) then
    assets.add("/opensb/compat/precursor-experience.treasurepools", sb.printJson(wrappers))
    for _, monster in ipairs({
        "crawlers/triplodish/spiderwalker2/spiderwalker2",
        "crawlers/triplodish/spiderwalker2/spiderwalker3",
        "flyers/precursorsentry/precursorsentry",
        "dungeon/cleaningbot/cleaningbot",
        "dungeon/repairbot/repairbot",
        "walkers/serpentdroidish/deathdroid/deathdroid",
        "walkers/serpentdroidish/deathdroid2/deathdroid2"
      }) do
      local path = "/monsters/" .. monster .. ".monstertype"
      if assets.exists(path) then
        local patches = {}
        for index, group in ipairs(assets.json(path).dropPools or {}) do
          for cause, original in pairs(group) do
            if replacements[original] then
              patches[#patches + 1] = {
                op = "replace", path = "/dropPools/" .. (index - 1) .. "/" .. cause,
                value = replacements[original]
              }
            end
          end
        end
        if #patches > 0 then
          local patchPath = "/opensb/compat/" .. monster .. ".loot.patch"
          assets.add(patchPath, sb.printJson(patches))
          assets.patch(path, patchPath)
        end
      end
    end
  end
end

-- These panes have fixed artwork and widget coordinates. Leave space for the
-- largest installed pane when the requested UI scale would clip it.
local minimumSize = assets.json("/interface.config").minimumInterfaceSize or {240, 240}
local originalWidth, originalHeight = minimumSize[1], minimumSize[2]
for _, panePath in ipairs({"/zb/researchTree/researchTree.config", "/interface/RPGskillbook/RPGskillbook.config"}) do
  if assets.exists(panePath) then
    local pane = assets.json(panePath)
    local background = pane.gui and pane.gui.background
    if background then
      local width, height = 0, 0
      for _, field in ipairs({"fileHeader", "fileBody", "fileFooter"}) do
        local image = background[field]
        if image and assets.exists(image) then
          local size = assets.image(image):size()
          width = math.max(width, size[1])
          height = height + size[2]
        end
      end
      if width > 0 and height > 0 then
        minimumSize = {math.max(minimumSize[1], width + 8), math.max(minimumSize[2], height + 8)}
      end
    end
  end
end
if minimumSize[1] > originalWidth or minimumSize[2] > originalHeight then
  local path = "/opensb/compat/mod-pane-size.patch"
  assets.add(path, sb.printJson({minimumInterfaceSize = minimumSize}))
  assets.patch("/interface.config", path)
end
