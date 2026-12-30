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
-- Nothing at the spawn says where a shrine is: the eagle marks the nearest
-- one the morning after the character's first night in a bed (on_slept).
-- Every number is data: sites.meaning(kind) is that kind's whole row in
-- game/data/sites.json (boss, gift, trophy, gift_radius_m, breach, reveals).

local P = {}

-- AETOS DIOS (ADR-022 decision 9): the eagle comes at gated points. A visit
-- asked for is a PROMISE kept on the character for this world
-- (player_state guide.pending.<id>) until it is heard (guide.done.<id>); the
-- visit itself is session state, so on_session_start asks again for every
-- promise still open. Each is owed once per character per world.
local function ask_guide(player, id)
  if player_state.get(player, "guide.done." .. id) then return end
  player_state.set(player, "guide.pending." .. id, true)
  local ok, why = guide.visit(player, id)
  if not ok and not tostring(why):find("already") then log("guide.visit " .. id .. ": " .. tostring(why)) end
end

-- What a visit puts on the map when it is heard: a site kind, marked at the
-- nearest of its kind to the player.
local GUIDE_MARKS = {hermit = "hermit_hut", copper = "hermit_hut", rested = "satyr_shrine"}

-- THE SHRINE IS EARNED BY A NIGHT'S SLEEP. The first visit only says to
-- build, keep warm and rest; where the satyrs leave their offerings is told
-- by the second, the morning after this character first sleeps in this
-- world -- so the first day is spent looking about rather than following a
-- mark. Both must have happened, in either order: someone who sleeps before
-- hearing the first visit hears that one first. Nobody who has already
-- killed the shrine's boss is sent to it.
local function ask_rested(player)
  if not player_state.get(player, "slept") then return end
  if not player_state.get(player, "guide.done.first_morning") then return end
  local m = sites.meaning(GUIDE_MARKS.rested) or {}
  if m.trophy and held(player, m.trophy) then return end
  ask_guide(player, "rested")
end

function P.on_slept(player)
  player_state.set(player, "slept", true)
  ask_rested(player)
end

-- THE SMITH'S QUEST (docs/adr-028-smith-quest.md). Copper is only rock until
-- Hephaestus is out of his cage: his tongs grant the `forge` capability the
-- furnace and everything of metal need (recipes.json `needs`). What each
-- PLAYER has heard is player state; the camp, the warden, the cage and where
-- the smith lives now are the WORLD's:
--   smith.camp         the site that is his (0 of 3 until it is chosen)
--   smith.id           his creature, wherever he stands
--   smith.warden       the warden's; smith.warden_dead once he is
--   smith.free         out of the cage;  smith.home  beside a furnace
local SMITH_GUARDS = {guard1 = "satyr", guard2 = "satyr", guard3 = "satyr"}

-- A creature or site id out of world state, an integer again.
local function id_of(key) return math.tointeger(world_state.get(key) or nil) end

-- The first ore: the eagle sends them back to the stranger with it, unless he
-- has already remembered.
local function ask_copper(player)
  local row = dialogue.npc("hermit") or {}
  if world_state.get("smith.free") then return end   -- there is nobody left to remember
  if row.ore and held(player, row.ore) and not player_state.get(player, "smith.told") then
    ask_guide(player, "copper")
  end
end

-- WHICH CAMP. One a world, chosen when someone is first told: best on the
-- start's own landmass and unexplored, then on it at all (a camp across water
-- is a worse surprise than one in a wood already walked), then unexplored,
-- then any. sites.list gives them nearest the start first, so among equals
-- the nearest wins.
local function smith_camp(player)
  local id = id_of("smith.camp")
  if id then return sites.get(id) end
  local best, rank = nil, 9
  for _, s in ipairs(sites.list("smith_camp")) do
    local seen = map.explored(s, player)
    local r = s.home and (seen and 2 or 1) or (seen and 4 or 3)
    if r < rank then best, rank = s, r end
  end
  if not best then return nil end
  local m = sites.meaning(best.kind) or {}
  local made, why = build.prefab(m.camp_prefab, best, (best.id % 4) * 90)
  if not made then
    log("could not put up the smith's camp at site " .. best.id .. ": " .. tostring(why))
    return nil
  end
  world_state.set("smith.camp", best.id)
  world_state.set("smith.id", spawn_creature("hephaestus", made.marks.hephaestus))
  world_state.set("smith.warden", spawn_creature("cyclops_warden", made.marks.cyclops_warden))
  for mark, kind in pairs(SMITH_GUARDS) do
    if made.marks[mark] then spawn_creature(kind, made.marks[mark]) end
  end
  log(string.format("the smith's camp is site %d (rank %d), %d pieces", best.id, rank, made.placed))
  return best
end

-- The stranger has remembered: the camp on this player's map, and his name.
local function smith_told(player, row)
  player_state.set(player, "smith.told", true)
  if row.name then player_state.set(player, "name.hermit", row.name) end
  -- An eagle still on his way with the same errand is not needed any more.
  player_state.set(player, "guide.done.copper", true)
  player_state.set(player, "guide.pending.copper", nil)
  local s = smith_camp(player)
  if not s then
    journal(player, "He could not say where the camp is.")
    return
  end
  local m = sites.meaning(s.kind) or {}
  map.mark(s, s.name, {player = player, kind = m.map_icon_told or "mark", site = s.id})
end

-- Once free he goes to live beside a furnace the player built: the one just
-- put up, or any that stands. The engine brings him when nobody is looking.
local function smith_settle(at)
  if not world_state.get("smith.free") or world_state.get("smith.home") then return end
  at = at or build.find("furnace")[1]
  if at then arrive("hephaestus", at) end
end

local function smith_talk(player, row)
  if not world_state.get("smith.free") then
    if held(player, row.key) or world_state.get("smith.warden_dead") then return row.freed end
    return row.caged
  end
  if not held(player, row.gift) then return row.teach end
  return world_state.get("smith.home") and row.home or row.waiting
end

local function smith_heard(convo, player, ev, row)
  if row.name and convo ~= row.caged then player_state.set(player, "name.hephaestus", row.name) end
  if convo == row.freed then
    if not world_state.get("smith.free") then
      build.remove("cage_door_bar", ev, 5)
      world_state.set("smith.free", true)
      take(player, row.key, 1)
      for _, p in ipairs(players_within(ev, 20)) do
        if not held(p, row.gift) then give(p, row.gift, 1) end
        journal(p, "Hephaestus is free. He will find you by the smoke of your furnace.")
      end
    end
    if not held(player, row.gift) then give(player, row.gift, 1) end
    smith_settle()
  elseif convo == row.teach and not held(player, row.gift) then
    give(player, row.gift, 1)
  end
end

function P.on_piece_placed(piece, pos, player)
  if piece == "furnace" then smith_settle(pos) end
end

function P.on_creature_arrived(kind, id, pos)
  if kind ~= "hephaestus" then return end
  local old = id_of("smith.id")
  if old and old ~= id then remove_creature(old) end
  world_state.set("smith.id", id)
  world_state.set("smith.home", true)
  for _, p in ipairs(players_within(pos, 60)) do
    journal(p, "Hephaestus has come to your furnace.")
  end
end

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
  -- The smith's warden: his key to everyone near, and the cage remembers he
  -- is dead, so a key lost or never taken up cannot strand the smith.
  if ev.id == id_of("smith.warden") then
    world_state.set("smith.warden_dead", true)
    local row = dialogue.npc("hephaestus") or {}
    for _, p in ipairs(players_within(pos, 40)) do
      if row.key and not held(p, row.key) then give(p, row.key, 1) end
      journal(p, "The warden is dead. There is a key on his belt.")
    end
    return
  end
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
    -- ... and Zeus' eagle comes down to say what the trophy is for.
    if meaning.guide_after then ask_guide(p, meaning.guide_after) end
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
  -- names that this player has not got on their map. None does today: the
  -- stone at the spawn named the satyr shrine until the eagle took that over
  -- (on_slept); later tiers' tablets will.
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
-- A site that is a PLACE SOMEONE LIVES (ADR-022 decision 7): its row's
-- `prefab` is put up the first time anyone comes near, the world's own
-- pieces, turned by the site's id so no two worlds' huts face one way; its
-- `npc` is put down at the prefab's mark of the same name. Once a world.
local function settle(site, meaning)
  if not meaning.prefab or world_state.get("built." .. site.id) then return end
  local yaw = (site.id % 4) * 90
  local made, why = build.prefab(meaning.prefab, site, yaw)
  if not made then
    log("could not put up " .. meaning.prefab .. " at site " .. site.id .. ": " .. tostring(why))
    return
  end
  world_state.set("built." .. site.id, true)
  if meaning.npc then
    local at = made.marks[meaning.npc] or site
    local id = spawn_creature(meaning.npc, at)
    if id then world_state.set("npc." .. site.id, id)
    else log("could not put the " .. meaning.npc .. " at site " .. site.id) end
  end
  log(string.format("put up %s at site %d (%d pieces, deck %.2f, yaw %d)", meaning.prefab, site.id,
                    made.placed, made.deck, yaw))
end

function P.on_site_discovered(site, player)
  local meaning = sites.meaning(site.kind) or {}
  settle(site, meaning)
  if meaning.map_icon then
    map.mark(site, site.name, {player = player, kind = meaning.map_icon, site = site.id, own = true})
  end
end

-- A CLUE item -- found, made, given or dropped, it reveals the same way:
-- a site of its kind this player has not got on their map, picked by the
-- world and the clue (or the nearest), marked but not explored. They know
-- where, not the way.
function P.on_item_received(item, count, player)
  -- The first pick held: the eagle comes to tell of the hermit.
  local hermit = dialogue.npc("hermit")
  for _, it in ipairs(hermit and hermit.earned_by or {}) do
    if it == item then ask_guide(player, "hermit") break end
  end
  if hermit and item == hermit.ore then ask_copper(player) end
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

-- TALKING (docs/adr-022-guide-and-hermit.md). E beside a creature whose row
-- is an `npc` raises on_npc_talk; what it says is dialogue.json's, and
-- WHICH conversation is decided here from its `npcs` row. Nothing happens
-- in the world until a conversation is heard to its last line
-- (on_dialogue_done): walk away mid-way and it reveals nothing.
--
-- What a person has been told is THEIRS and this world's (player_state, on
-- the character): another character in the same world meets the hermit
-- afresh.

-- Which npc kind each player is talking to, and the conversation: a moment, and
-- not saved. One walked away from raises nothing, so what is here may be old:
-- only the conversation it names is his.
local talking = {}

-- Has this player ever held one of the items the row is earned by?
local function earned(player, row)
  for _, item in ipairs(row.earned_by or {}) do
    if held(player, item) then return true end
  end
  return false
end

function P.on_npc_talk(kind, id, player, ev)
  local row = dialogue.npc(kind)
  if not row then
    log("on_npc_talk: dialogue.json has no npc row for " .. kind)
    return
  end
  local convo
  if kind == "hephaestus" then
    convo = smith_talk(player, row)
  elseif not earned(player, row) then
    convo = row.rebuke
  elseif player_state.get(player, "told." .. kind) then
    convo = row.again
    if player_state.get(player, "smith.told") then
      convo = world_state.get("smith.free") and row.home or row.after
    elseif world_state.get("smith.free") then
      -- Somebody else let him out before this one heard of it.
      convo = row.home
    elseif row.ore and carries(player, row.ore) > 0 then
      convo = row.memory
    elseif row.ore and held(player, row.ore) then
      convo = row.show
    end
  else
    convo = row.first
  end
  if not convo then return end
  local ok, why = dialogue.start(player, convo, {creature = id})
  if ok then talking[player] = {kind = kind, convo = convo}
  else log("on_npc_talk " .. kind .. ": " .. tostring(why)) end
end

function P.on_dialogue_done(convo, player, ev)
  local was = talking[player]
  if not was or was.convo ~= convo then return end
  talking[player] = nil
  local kind = was.kind
  local row = kind and dialogue.npc(kind)
  if row and kind == "hephaestus" then smith_heard(convo, player, ev, row) return end
  if row and row.name and row.home == convo then player_state.set(player, "name." .. kind, row.name) end
  if row and row.memory == convo then
    if not player_state.get(player, "smith.told") then smith_told(player, row) end
    return
  end
  -- Only the conversation that tells (the row's `first`) changes anything.
  if not row or row.first ~= convo then return end
  if player_state.get(player, "told." .. kind) then return end
  player_state.set(player, "told." .. kind, true)
  local r = row.reveal
  if not r then return end
  -- The nodes nearest where HE stands, not where the player does.
  local nodes = rocks.nearest(r.rock, ev, r.count or 3, r.max_m or 3000)
  for _, n in ipairs(nodes) do
    map.mark(n, r.label or "Ore", {player = player, kind = r.icon or "mark"})
  end
  log(string.format("%s told player %d of %d %s nodes", kind, player, #nodes, r.rock))
  if #nodes == 0 then journal(player, "He knew of nothing near enough to tell you.") end
end

-- A SESSION BEGAN in this world (the menu's Play or Continue): every visit
-- promised and not yet heard is asked for again, and a character's first
-- morning here is owed one.
function P.on_session_start(player)
  for _, k in ipairs(player_state.keys(player)) do
    local id = k:match("^guide%.pending%.(.+)$")
    if id then guide.visit(player, id) end
  end
  ask_guide(player, "first_morning")
  -- A pick ALREADY held and the hermit not yet told of: the event that asks
  -- for it is a moment, and a character can have passed it unheard (a pick
  -- made before crafting raised on_item_received did exactly that).
  local hermit = dialogue.npc("hermit")
  for _, it in ipairs(hermit and hermit.earned_by or {}) do
    if held(player, it) then ask_guide(player, "hermit") break end
  end
  ask_copper(player)
  smith_settle()   -- an arrival asked for is session state: ask again
end

-- A visit HEARD: the promise kept, and what it puts on the map.
function P.on_guide_done(id, player)
  player_state.set(player, "guide.pending." .. id, nil)
  player_state.set(player, "guide.done." .. id, true)
  if id == "first_morning" then ask_rested(player) end
  local kind = GUIDE_MARKS[id]
  if kind then
    local at = player_pos(player)
    local site = at and sites.nearest(kind, at)
    if site then
      local m = sites.meaning(kind) or {}
      map.mark(site, site.name, {player = player, kind = m.map_icon or "mark", site = site.id})
    else
      log("on_guide_done " .. id .. ": no " .. kind .. " in this world")
    end
  end
  log("the eagle's visit '" .. id .. "' was heard by player " .. player)
end

return P
