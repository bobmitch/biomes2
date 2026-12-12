-- The Amalthea (game/data/creatures.json): a Greek sheep, kept for wool
-- and mutton. docs/adr-017-wildlife.md, decision 4.
--
--   GRAZE   the herd ambles about its own middle: a sheep more than
--           STRAY metres from the rest walks back to them, the others take
--           a few steps now and then
--   FLEE    something it fears came near -- the player seen within
--           FLEE_SEEN or heard within FLEE_HEARD, any creature its row
--           `fears` seen within FLEE_SEEN, a blow, or one of its herd
--           raising the alarm. It runs FLEE_DIST metres away from it, on
--           its mesh, and tells the herd within ALARM_R. It keeps running
--           while the threat is still about.
--   WARY    out of reach of it: stands facing where it was for WARY_FOR
--           seconds, then grazes again where it now stands
--
-- It never fights. A crouching, slow player can get close: crouch-walking
-- is 35 dB, heard to under 2 m by its 30 dB threshold, and a crouched
-- player is half as visible.

local GRAZE, FLEE, WARY = 0, 1, 2

local FLEE_SEEN = 22.0     -- the player or a feared creature seen this near: run
local FLEE_HEARD = 14.0    -- the player heard this near: run
local FLEE_DIST = 30.0     -- how far each leg of a flight goes
local SAFE = 35.0          -- a threat further than this is not chased away from
local CALM_AFTER = 3.0     -- seconds with no threat before a flight ends
local WARY_FOR = 4.0
local ALARM_R = 18.0       -- the herd it tells
local STRAY = 9.0          -- further than this from the herd's middle: go back
local HERD_R = 30.0        -- who counts as its herd
local AMBLE = 5.0          -- a grazing step about the middle

-- Per creature, this session: its own clock, the last threat (x, y, z and
-- when it was last sensed on that clock), when it next ambles.
local clock, threat, amble_at = {}, {}, {}

local M = {}

local function now(c) return clock[c:id()] or 0.0 end

-- Something to run from at (x, y, z). `tell`: raise the alarm.
local function panic(c, x, y, z, tell)
	local id = c:id()
	local t = threat[id]
	local fresh = not t or c:state() ~= FLEE
	threat[id] = {x = x, y = y, z = z, at = now(c)}
	if fresh or not c:moving() then
		c:flee_from(x, z, FLEE_DIST, "run")
	end
	c:set_state(FLEE)
	c:set_anim("idle")
	if tell then c:alarm(ALARM_R, x, y, z) end
end

-- The body: grazing whenever it is not running or watching.
function M.on_wake(c)
	if c:state() == GRAZE then c:set_anim("graze")
	elseif c:state() == WARY then c:set_anim("alert") end
end

function M.on_see(c, ev)
	if c:fears_player() and ev.dist < FLEE_SEEN then panic(c, ev.x, ev.y, ev.z, true) end
end

function M.on_hear(c, ev)
	if c:fears_player() and ev.dist < FLEE_HEARD then panic(c, ev.x, ev.y, ev.z, true) end
end

function M.on_see_creature(c, ev)
	if ev.fear == 1 and ev.dist < FLEE_SEEN then panic(c, ev.x, ev.y, ev.z, true) end
end

function M.on_alarm(c, ev)
	-- A herd-mate saw something. Run from IT, not from the herd-mate.
	if ev.dist < SAFE then panic(c, ev.x, ev.y, ev.z, false) end
end

function M.on_hurt(c, ev)
	panic(c, ev.x, ev.y, ev.z, true)
end

function M.on_think(c, dt)
	local id = c:id()
	clock[id] = (clock[id] or 0.0) + dt
	local s, t = c:state(), c:state_time()
	if s == FLEE then
		local th = threat[id]
		if not th then
			c:set_state(WARY)
			c:set_anim("alert")
			return
		end
		local x, _, z = c:pos()
		local dx, dz = x - th.x, z - th.z
		local far = dx * dx + dz * dz > SAFE * SAFE
		local recent = now(c) - th.at < CALM_AFTER
		if not c:moving() then
			if recent and not far then
				c:flee_from(th.x, th.z, FLEE_DIST, "run")
			else
				c:set_state(WARY)
				c:set_anim("alert")
				c:face(th.x, th.z)
			end
		end
	elseif s == WARY then
		local th = threat[id]
		if th then c:face(th.x, th.z) end
		if t > WARY_FOR then
			threat[id] = nil
			amble_at[id] = nil
			c:set_state(GRAZE)
			c:set_anim("graze")
		end
	else
		-- GRAZE: keep with the herd, amble about its middle.
		if c:moving() then return end
		local x, _, z = c:pos()
		local kx, ky, kz, n = c:kin(HERD_R)
		if n and n > 0 then
			local dx, dz = x - kx, z - kz
			if dx * dx + dz * dz > STRAY * STRAY then
				local px, py, pz = c:random_point(3.0, kx, kz)
				if px then c:move_to(px, py, pz, "walk") end
				return
			end
		end
		amble_at[id] = amble_at[id] or (t + 6.0 + 8.0 * c:random())
		if t >= amble_at[id] then
			amble_at[id] = nil
			local cx, cz = x, z
			if n and n > 0 then cx, cz = kx, kz end
			local px, py, pz = c:random_point(AMBLE, cx, cz)
			if px then c:move_to(px, py, pz, "walk") end
		end
	end
end

return M
