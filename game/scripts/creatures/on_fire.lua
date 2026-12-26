-- ANY CREATURE THAT IS ALIGHT AND MINDS IT (docs/adr-034, decision 13): its
-- row's `on_fire` in game/data/creatures.json. This runs in place of its own
-- script until the fire is out; then that goes on from where it was.
--
--   panic    runs about, never far one way
--   water    makes for the nearest water within reach, which puts it out;
--            with none, or no way to it, panics
--   fight    minds nothing: never comes here (the bosses)
--
-- What it was swinging was lost as it caught fire, and nothing it sees or
-- hears reaches it. on_start(c) once, then on_think(c, dt) every tick.

local WATER_WITHIN = 24.0   -- metres; a burn is four seconds or so
local DASH = 9.0            -- how far each run of a panic goes, at most
local TURN_AFTER = 0.9      -- ... and how long before it swerves

local goal = {}             -- per creature: {x, y, z, t, water}

local M = {}

local function dash(c)
	local x, _, z = c:pos()
	local px, py, pz = c:random_point(DASH, x, z)
	goal[c:id()] = px and {x = px, y = py, z = pz, t = 0.0} or nil
	if px then c:move_to(px, py, pz, "run") end
end

function M.on_start(c)
	c:set_anim("alert")
	if c:on_fire() == "water" then
		local x, y, z = c:water(WATER_WITHIN)
		if x then
			goal[c:id()] = {x = x, y = y, z = z, t = 0.0, water = true}
			c:move_to(x, y, z, "run")
			return
		end
	end
	dash(c)
end

function M.on_think(c, dt)
	local g = goal[c:id()]
	if g then g.t = g.t + dt end
	if not g or (g.t > 0.3 and not c:moving()) or (not g.water and g.t > TURN_AFTER) then
		dash(c)
	else
		-- Struck meanwhile, its own script has sent it after whoever did it.
		c:move_to(g.x, g.y, g.z, "run")
	end
end

return M
