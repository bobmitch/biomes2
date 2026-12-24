-- Hephaestus (game/data/creatures.json, docs/adr-028-smith-quest.md): he
-- stands where he was put -- his cage, then beside the player's furnace --
-- and turns to face whoever comes near. Lame, so he does not potter; what he
-- SAYS and where he goes next are progression.lua's.

local HEED_M = 6.0

local M = {}

function M.on_wake(c)
	c:set_anim("idle")
end

function M.on_think(c, dt)
	local d = c:player_distance()
	if d and d < HEED_M then
		local px, _, pz = c:player()
		c:face(px, pz)
	end
end

return M
