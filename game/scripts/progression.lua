-- Progression (ADR-015 decision 8): the rules of a world's progress, in
-- Lua, so a boss, a Gift or the breach is a script and data and never a
-- change to the engine. engine/progress/progression.h lists the events this
-- table may answer and the verbs it may call.
--
-- What the world remembers -- decision 8's "each boss defeated, the breach
-- point and which tablets have been read" -- is written into world_state,
-- saved with the WORLD (decision 10), so it survives a quit and a second
-- character in the same world sees it.
--
-- PHASE 6, THE TIER-1 LOOP: an offering at a satyr shrine summons the Satyr
-- Lord there; his death gives the Gift and the trophy to every player within
-- the shrine's gift_radius_m, and -- the FIRST time in a world -- Zeus'
-- bolt bores the breach through the ring at the point nearest the shrine.
-- The oracle tablet at the spawn marks the nearest shrine on the reader's
-- map. Every number is data: sites.meaning(kind) is that kind's whole row in
-- game/data/sites.json (boss, gift, trophy, gift_radius_m, breach, reveals).

local P = {}

-- One word per key, so a key is `prefix.part.part`.
local function bump(key)
  local n = world_state.get(key) or 0
  world_state.set(key, n + 1)
  return n + 1
end

function P.on_offering_placed(site, item, player)
  local n = bump("offerings." .. site.kind)
  world_state.set("offering.last_site", site.id)
  local meaning = sites.meaning(site.kind) or {}
  log(string.format("offering %d at %s %d (%s) by player %d", n, site.kind, site.id, item, player))
  if not meaning.boss then
    journal(player, "You laid an offering at the " .. site.name .. ".")
    return
  end
  -- One boss a shrine at a time: an offering while he stands there is
  -- taken and answered by nothing more.
  if world_state.get("boss_at." .. site.id) then
    say(player, "The shrine is already answered.")
    return
  end
  -- A few metres off the shrine, so he does not stand inside its stone.
  local id = spawn_creature(meaning.boss, {x = site.x + 6, y = site.y, z = site.z})
  if not id then
    journal(player, "You laid an offering at the " .. site.name .. ". Nothing answers.")
    log("could not summon " .. tostring(meaning.boss) .. " at " .. site.id)
    return
  end
  -- So his death knows which shrine called him, and so its Gift and
  -- whether it breaches. Saved with the world: a fight left and come back
  -- to is still the same fight.
  world_state.set("summoned." .. id, site.id)
  world_state.set("boss_at." .. site.id, id)
  journal(player, "You laid an offering at the " .. site.name .. ". Something answers.")
  say(player, "Something answers the offering.")
end

function P.on_creature_killed(kind, pos, ev)
  -- Every kill of every kind, so "has the Satyr Lord died in this world"
  -- is world_state.get("killed.satyr_lord").
  bump("killed." .. kind)
  -- World state keeps NUMBERS as floats, and "x" .. 2550136832.0 is not
  -- "x" .. 2550136832: back to an integer before it is a key again.
  local site_id = math.tointeger(world_state.get("summoned." .. ev.id) or nil)
  if not site_id then return end
  world_state.set("summoned." .. ev.id, nil)
  world_state.set("boss_at." .. site_id, nil)
  local site = sites.get(site_id)
  local meaning = site and sites.meaning(site.kind) or {}
  -- THE GIFT, to every player within the radius when he dies (decision 8):
  -- held, so it teaches what it unlocks, and kept through death.
  local r = meaning.gift_radius_m or 40
  for _, p in ipairs(players_within(pos, r)) do
    if meaning.gift then give(p, meaning.gift, 1) end
    if meaning.trophy then give(p, meaning.trophy, 1) end
    journal(p, "The " .. kind:gsub("_", " ") .. " is dead.")
  end
  -- THE BREACH, once a world: Zeus' bolt on the ring nearest the shrine.
  if meaning.breach and site and not world_state.get("breach.done") then
    local at = edit.breach(site, {bolt = true, blast = true})
    if at then
      world_state.set("breach.done", true)
      world_state.set("breach.x", at.x)
      world_state.set("breach.z", at.z)
      map.mark(at, "The breach", {kind = "mark"})
      log(string.format("breach at %.0f %.0f after %s %d", at.x, at.z, kind, ev.id))
    else
      log("the breach did not start (" .. kind .. " " .. ev.id .. ")")
    end
  end
end

function P.on_tablet_read(site, player)
  local key = "tablet." .. site.id
  local first = not world_state.get(key)
  world_state.set(key, true)
  local meaning = sites.meaning(site.kind) or {}
  -- An oracle tablet (decision 7) marks the NEAREST site of the kind it
  -- names that this player has not got on their map. The tier-1 tablet
  -- stands at the spawn and names the satyr shrine.
  if meaning.reveals then
    local s = sites.reveal(meaning.reveals, {player = player, pick = "nearest", from = site})
    if s then
      local m = sites.meaning(s.kind) or {}
      map.mark(s, s.name, {player = player, kind = m.map_icon or "mark", site = s.id})
      say(player, "The tablet shows the way to a " .. s.name .. ".")
    elseif first then
      journal(player, "The tablet shows nothing you have not already found.")
    end
  elseif first then
    journal(player, "You read the tablet at the " .. site.name .. ".")
  end
end

-- THE MAP (ADR-016 phase 4). Coming within map.json's discover_m of a site
-- raises this ONCE per character per site; a kind whose sites.json row has a
-- map_icon is pinned with it -- as the PLAYER's own (own = true): they found
-- it, so it is theirs to remove, and since discovery is raised once a pin
-- they remove stays gone. Ruins and the like are discovered and not pinned;
-- which kinds earn a pin is decided here, and is still open.
function P.on_site_discovered(site, player)
  local meaning = sites.meaning(site.kind) or {}
  if meaning.map_icon then
    map.mark(site, site.name, {player = player, kind = meaning.map_icon, site = site.id, own = true})
  end
end

-- A CLUE item -- found, made, given or dropped, it reveals the same way:
-- a site of its kind this player has not got on their map, picked by the
-- world and the clue (or the nearest), marked but not explored. They know
-- where, not the way.
function P.on_item_received(item, count, player)
  local clue = items.clue(item)
  if not clue then return end
  -- Each one is a clue: two scraps picked up together reveal two places,
  -- since reveal skips what this player already has marked.
  for _ = 1, count do
    local site = sites.reveal(clue.kind, {player = player, pick = clue.pick, clue = item})
    if not site then
      journal(player, "The scrap shows nothing you have not already found.")
      return
    end
    local meaning = sites.meaning(site.kind) or {}
    map.mark(site, site.name, {player = player, kind = meaning.map_icon or "mark", site = site.id})
  end
end

return P
