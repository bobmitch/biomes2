-- The goat (game/data/creatures.json): a wild hill goat with heavy curled
-- horns -- the mouflon until 2026-12-19. TERRITORIAL, not hostile: it lets
-- the player be until they come within PROVOKE_M AND it sees or hears them
-- there (or strikes it), then it stamps, charges and rears. Out of that
-- range it grazes on, whatever it sees. docs/adr-017-wildlife.md, decision 4.
--
-- What else it goes for is its row's `hunts`: any creature native to another
-- biome, on sight -- never its own herd, the sheep or a satyr (unless struck).
--
--   IDLE    grazes, a short walk about home every so often
--   ALERT   provoked: stops, faces it and stamps for ALERT_FOR seconds --
--           the telegraph before the charge
--   CHARGE  runs at it
--   ATTACK  within its reach: faces it, rears and comes down on it, a leap of a
--           couple of metres (docs/adr-035): it turns after its target while
--           it is up, but never past 90 degrees of the way it faced, so
--           getting round it is safe. Then its recovery.
--   SEARCH  lost it for LOSE_AFTER seconds: walks to where it last was
--   RETURN  walks home, then grazes
--
-- Struck, it turns on whoever did it. A nearer target than its current one
-- takes over only if it is clearly nearer (SWITCH_GAIN), so it does not
-- flick between two. Once it is after the player it keeps after them at any
-- distance while it can see or hear them; PROVOKE_M is only what starts it.

local IDLE, ALERT, CHARGE, ATTACK, SEARCH, RETURN = 0, 1, 2, 3, 4, 5

local ALERT_FOR = 0.6
local LOSE_AFTER = 4.0
local REACH_PAD = 0.3
local HOLD_GIVE = 1.3
local SWITCH_GAIN = 4.0    -- metres nearer before it changes target
local WANDER = 14.0
local LEASH = 70.0         -- this far from home it gives up and goes back
local PROVOKE_M = 5.0      -- the player within this, seen or heard, sets it off

-- Per creature, this session: its clock, its target ({who = "player" or a
-- creature id, x, y, z, at}), when it next wanders.
local clock, target, wander_at = {}, {}, {}

local M = {}

local function now(c) return clock[c:id()] or 0.0 end

local function hunting(s) return s == ALERT or s == CHARGE or s == ATTACK end

-- Seen (or felt) `who` at (x, y, z), `dist` away.
local function sighted(c, who, x, y, z, dist)
	local id = c:id()
	local cur = target[id]
	if cur and cur.who ~= who and now(c) - cur.at < LOSE_AFTER then
		-- Already after something: only a clearly nearer one takes over.
		local px, _, pz = c:pos()
		local cd = math.sqrt((cur.x - px) ^ 2 + (cur.z - pz) ^ 2)
		if dist > cd - SWITCH_GAIN then return end
	end
	target[id] = {who = who, x = x, y = y, z = z, at = now(c)}
	c:set_mark(x, y, z)
	if not hunting(c:state()) then
		c:stop()
		c:set_state(ALERT)
		c:face(x, z)
	end
	c:set_anim("alert")
end

function M.on_wake(c)
	c:set_anim(hunting(c:state()) and "alert" or "graze")
end

-- The player, seen or heard: within PROVOKE_M it is provoked; already
-- after them, it keeps track of where they are at any distance.
local function sensed_player(c, ev)
	if not c:hunts_player() then return end
	local tg = target[c:id()]
	local after = hunting(c:state()) and tg and tg.who == "player"
	if after then
		tg.x, tg.y, tg.z, tg.at = ev.x, ev.y, ev.z, now(c)
		c:set_mark(ev.x, ev.y, ev.z)
	elseif ev.dist <= PROVOKE_M then
		sighted(c, "player", ev.x, ev.y, ev.z, ev.dist)
	end
end

function M.on_see(c, ev) sensed_player(c, ev) end

function M.on_hear(c, ev) sensed_player(c, ev) end

function M.on_see_creature(c, ev)
	if ev.hunt == 1 then sighted(c, ev.id, ev.x, ev.y, ev.z, ev.dist) end
end

function M.on_hurt(c, ev)
	local who = (ev.attacker and ev.attacker ~= 0) and ev.attacker or "player"
	-- Struck, it goes for the striker at once: no stamping about first.
	target[c:id()] = {who = who, x = ev.x, y = ev.y, z = ev.z, at = now(c)}
	c:set_mark(ev.x, ev.y, ev.z)
	c:face(ev.x, ev.z)
	if c:state() ~= ATTACK then c:set_state(CHARGE) end
	c:set_anim("alert")
end

-- Where its target is now, or nil if it is gone. A creature it has seen
-- in the last LOSE_AFTER seconds is followed; the player only while seen
-- or heard (sensed_player refreshes it), so hiding works.
local function locate(c, tg)
	if tg.who == "player" then return tg.x, tg.y, tg.z end
	local x, y, z = c:creature(tg.who)
	if not x then return nil end
	tg.x, tg.y, tg.z = x, y, z
	return x, y, z
end

function M.on_think(c, dt)
	local id = c:id()
	clock[id] = (clock[id] or 0.0) + dt
	local s, t = c:state(), c:state_time()
	local tg = target[id]
	local px, py, pz = c:pos()

	if hunting(s) then
		local hx, hy, hz = c:home()
		local gone = not tg or now(c) - tg.at > LOSE_AFTER
		local tx, ty, tz
		if not gone then tx, ty, tz = locate(c, tg) end
		if not tx then gone = true end
		if not gone and (px - hx) ^ 2 + (pz - hz) ^ 2 > LEASH * LEASH then gone = true end
		if gone then
			target[id] = nil
			c:set_state(SEARCH)
			c:set_anim("idle")
			local mx, my, mz = c:mark()
			c:move_to(mx, my, mz, "walk")
			return
		end
		local dist = math.sqrt((tx - px) ^ 2 + (ty - py) ^ 2 + (tz - pz) ^ 2)
		local reach = c:attack_reach()
		if s == ALERT then
			c:face(tx, tz)
			if t >= ALERT_FOR then c:set_state(CHARGE) end
		elseif s == CHARGE then
			if dist <= reach - REACH_PAD then
				c:stop()
				c:set_state(ATTACK)
			else
				c:move_to(tx, ty, tz, "run")
			end
		end
		if c:state() == ATTACK then
			c:face(tx, tz)
			if c:attacking() then
				c:stop()   -- the blow has its body
			elseif dist <= reach then
				c:stop()
				-- It rears only at what is in front of it: round behind, it
				-- has to turn first.
				local yaw = c:yaw()
				if (tx - px) * math.sin(yaw) + (tz - pz) * math.cos(yaw) < 0.7 * math.sqrt((tx - px) ^ 2 + (tz - pz) ^ 2) then return end
				if tg.who == "player" then c:attack() else c:attack_creature(tg.who) end
			elseif dist > reach + HOLD_GIVE then
				c:set_state(CHARGE)
			else
				c:move_to(tx, ty, tz, "walk")
			end
		end
	elseif s == SEARCH then
		if not c:moving() then
			c:set_state(RETURN)
			local hx, hy, hz = c:home()
			c:move_to(hx, hy, hz, "walk")
		end
	elseif s == RETURN then
		if not c:moving() then
			c:set_state(IDLE)
			c:set_anim("graze")
		end
	else
		if c:moving() then
			wander_at[id] = nil
		else
			wander_at[id] = wander_at[id] or (t + 5.0 + 10.0 * c:random())
			if t >= wander_at[id] then
				wander_at[id] = nil
				local x, y, z = c:random_point(WANDER)
				if x then c:move_to(x, y, z, "walk") end
			end
		end
	end
end

return M
