-- The game's script entry point, run once by engine/ui/ui.cpp after the
-- engine is up. Everything the UI does is decided here and in the modules it
-- loads; C++ only routes input and calls the `game` hooks below.
--
-- Available: the `engine` module (engine/ui/script_api.h) and RmlUi's Lua
-- API (`rmlui`, documents, elements, events).

package.path = "game/scripts/?.lua;" .. package.path

-- Titles and buttons, then everything else (common.rcss says which is which).
-- Lato and the mono face are the frame profile's, whose rows are too small for
-- the others; Lato also stands in for a glyph they have not got.
local FONTS = {
	"game/ui/fonts/MarcellusSC-Regular.ttf",
	"game/ui/fonts/GFSNeohellenic.ttf",
	"game/ui/fonts/GFSNeohellenicBold.ttf",
	"game/ui/fonts/GFSNeohellenicItalic.ttf",
	"game/ui/fonts/GFSNeohellenicBoldItalic.ttf",
	"third_party/RmlUi/Samples/assets/LatoLatin-Bold.ttf",
	"third_party/RmlUi/Samples/assets/RobotoMono-Regular.ttf",
}
for _, f in ipairs(FONTS) do
	if not rmlui:LoadFontFace(f) then engine.log("could not load font " .. f) end
end
rmlui:LoadFontFace("third_party/RmlUi/Samples/assets/LatoLatin-Regular.ttf", true)

local settings = require("settings")
require("hud")
require("craft")        -- before the inventory: its document holds the craft list
require("inventory")
require("journal")
require("build")        -- the hammer's menu: what is PLACED, never made
require("ping")         -- the map's ping, in the play view
require("map")          -- M: the full map (ADR-016)
require("menu")
require("mainmenu")     -- what a window opens on: characters, worlds, play
require("death")
require("sleep")       -- a night in a claimed bed, faded by the engine
require("loading")     -- until the world is in and the player stands in it
require("dialogue")    -- what is said to the player (ADR-022)
require("tuning")
require("profile")     -- F2: where a frame goes

local ctx = rmlui.contexts["main"]

game = {}

-- Esc, F1, F2, `, Tab, E, J, M, 1-9 and the right and middle mouse buttons reach here
-- before anything else sees them (engine/ui/ui.cpp). Return true to consume
-- the key; the buttons then never reach the window's own bindings.
function game.on_key(name)
	-- The main menu and the death screen take every key: there is no game
	-- behind the first, and the second goes on its own.
	if mainmenu.is_open() then
		if name == "escape" then mainmenu.back() end
		if name == "f2" then profile.cycle() end
		return name == "escape" or name == "f1" or name == "grave" or name == "f2"
	end
	if death.is_open() then
		if name == "escape" then death.close() end
		return true
	end
	-- Loading, there is nothing to act on yet.
	if loading.is_open() then return true end
	-- Asleep, nothing is the player's to do: the engine wakes them.
	if sleep.is_open() then return true end
	-- Naming a marker: Escape leaves the box, and no key does anything else.
	-- The mouse buttons are the map's still.
	if map.editing() and name ~= "rmb" and name ~= "mmb" then
		if name == "escape" then map.edit_cancel() end
		return true
	end
	if name == "escape" then
		if map.is_open() then map.close()
		elseif build.is_open() then build.close()
		elseif journal.is_open() then journal.close()
		elseif inventory.is_open() then inventory.close()
		elseif menu.is_open() then menu.back()
		else menu.open() end
		return true
	elseif name == "f1" or name == "grave" then
		tuning.toggle()
		return true
	elseif name == "f2" then
		profile.cycle()
		return true
	end
	-- The rest are play's: behind the menu they are the menu's.
	if menu.is_open() then return false end
	-- Right mouse with the hammer out is the BUILD MENU. Anywhere else it
	-- is the window's (the jackhammer's fill, the mouse capture), so this
	-- returns false and lets it through.
	if name == "rmb" then
		if build.is_open() then build.close() return true end
		if inventory.is_open() or journal.is_open() then return false end
		local p = engine.player()
		if engine.captured() and p and p.hand == "hammer" then
			build.open()
			return true
		end
		return false
	end
	-- Middle mouse takes a built piece back, which is the window's job; it
	-- is consumed only while the menu has the mouse.
	if name == "mmb" then return build.is_open() end
	if name == "kp_plus" or name == "kp_minus" then
		map.mini_zoom(name == "kp_plus" and 1 or -1)
		return true
	end
	if name == "m" then
		if inventory.is_open() then inventory.close(false) end
		if journal.is_open() then journal.close(false) end
		if build.is_open() then build.close(false) end
		map.toggle()
		return true
	end
	-- E brought a station's panel up, so E puts it away.
	if name == "e" then
		if inventory.is_open() and inventory.at_station() then inventory.close() return true end
		return false
	end
	if name == "tab" then
		if map.is_open() then map.close(false) end
		if journal.is_open() then journal.close() end
		if build.is_open() then build.close(false) end
		inventory.toggle()
		return true
	end
	if name == "j" then
		if map.is_open() then map.close(false) end
		if inventory.is_open() then inventory.close(false) end
		if build.is_open() then build.close(false) end
		journal.toggle()
		return true
	end
	local n = tonumber(name)
	if n and n >= 1 and n <= 8 then
		if inventory.is_open() and inventory.assign(n) then return true end
		engine.use_slot(n)
		if inventory.is_open() then inventory.refresh() end
		return true
	end
	return false
end

-- Every frame, on the wall clock (it runs while paused).
function game.on_update(dt)
	tuning.update(dt)
	profile.update(dt)
	menu.update()
	mainmenu.update()
	death.update(dt)
	sleep.update()
	loading.update()
	if menu.is_open() and inventory.is_open() then inventory.close(false) end
	if menu.is_open() and journal.is_open() then journal.close(false) end
	if menu.is_open() and build.is_open() then build.close(false) end
	if menu.is_open() and map.is_open() then map.close(false) end
	inventory.update()
	journal.update()
	build.update()
	-- The minimap shows whenever nothing covers the play view.
	local front = mainmenu.is_open() or death.is_open() or sleep.is_open() or loading.is_open()
	map.update(not (front or menu.is_open() or inventory.is_open() or journal.is_open() or build.is_open()
		or tuning.is_shown()))   -- the panel stands where the minimap does
	-- The HUD would draw over the map's chrome; the map has the player.
	hud.update(front or menu.is_open() or map.is_open())
	dialogue.update(front or menu.is_open() or map.is_open())
	ping.update(dt, not (front or menu.is_open() or map.is_open()))
end

-- First, so the menu and the panel draw over it.
hud.init(ctx)
ping.init(ctx)
inventory.init(ctx)
journal.init(ctx)
build.init(ctx)
map.init(ctx)
if not menu.init(ctx) then error("the pause menu did not load") end
if not mainmenu.init(ctx) then error("the main menu did not load") end
death.init(ctx)
sleep.init(ctx)
loading.init(ctx)
dialogue.init(ctx)
tuning.init(ctx)
profile.init(ctx)
settings.apply(settings.load())
engine.log("game scripts up")
