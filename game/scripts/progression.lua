-- Progression (ADR-015 decision 8): the rules of a world's progress, in
-- Lua, so a boss, a Gift or the breach is a script and data and never a
-- change to the engine. engine/progress/progression.h lists the events this
-- table may answer and the verbs it may call.
--
-- PHASE 5 SHIPS THE RECORDING HALF and nothing that summons. What the world
-- remembers -- decision 8's "each boss defeated, the breach point and which
-- tablets have been read" -- is written here into world_state, which is
-- saved with the WORLD (decision 10), so it survives a quit and a second
-- character in the same world sees it. Phase 6 adds the Satyr Lord: an
-- offering at a shrine summons him (spawn_creature, and edit.prepare_crater
-- for the breach), his death gives the Gift to every player within the
-- radius (players_within, give) and commits the breach once (world_state
-- says whether it has fired). Every number it needs is data:
-- sites.meaning(kind) is that kind's whole row in game/data/sites.json.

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
  if meaning.boss then
    -- Phase 6: summon meaning.boss here. Until then the shrine takes the
    -- offering and nothing answers, which is said rather than silent.
    journal(player, "You laid an offering at the " .. site.name .. ". Nothing answers -- yet.")
  else
    journal(player, "You laid an offering at the " .. site.name .. ".")
  end
  log(string.format("offering %d at %s %d (%s) by player %d", n, site.kind, site.id, item, player))
end

function P.on_creature_killed(kind, pos, ev)
  -- Every kill of every kind, so "has the Satyr Lord died in this world"
  -- is `world_state.get("killed.satyr_lord")` when he exists.
  bump("killed." .. kind)
end

function P.on_tablet_read(site, player)
  local key = "tablet." .. site.id
  local first = not world_state.get(key)
  world_state.set(key, true)
  if first then
    -- Phase 6 marks the nearest candidate of the next boss here.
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
