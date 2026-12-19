-- The hermit (game/data/creatures.json, docs/adr-022-guide-and-hermit.md):
-- an old man who keeps to his fire. He never fights and never runs; no blow
-- touches him (his row is an `npc`). What he SAYS is progression.lua's, on
-- E beside him -- this is only how he stands about.
--
--   POTTER  he ambles a few steps about his home now and then
--   HEED    someone is within HEED metres: he stops and turns to face them,
--           and keeps facing them while they stay

local POTTER, HEED = 0, 1

local HEED_M = 5.0        -- he turns to face anyone this near
-- How far from home he potters. Home is 3.2 m from his fire (prefabs.json's
-- mark), and the fire's top is low enough for the navmesh to call it ground:
-- at 3 m he walked onto it.
local AMBLE_M = 1.2
local AMBLE_EVERY = 12.0  -- seconds between steps, about

local M = {}

-- Per creature, this session: its own clock and when it next ambles.
local clock, amble_at = {}, {}

function M.on_wake(c)
	c:set_anim("idle")
end

function M.on_think(c, dt)
	local id = c:id()
	local t = (clock[id] or 0.0) + dt
	clock[id] = t
	local d = c:player_distance()
	if d and d < HEED_M then
		local px, _, pz = c:player()
		if c:state() ~= HEED then
			c:stop()
			c:set_state(HEED)
		end
		c:face(px, pz)
		return
	end
	if c:state() ~= POTTER then
		c:set_state(POTTER)
		amble_at[id] = t + AMBLE_EVERY * (0.5 + c:random())
	end
	if not c:moving() and t >= (amble_at[id] or 0.0) then
		local x, y, z = c:random_point(AMBLE_M)
		if x then c:move_to(x, y, z, "walk") end
		amble_at[id] = t + AMBLE_EVERY * (0.5 + c:random())
	end
end

return M
