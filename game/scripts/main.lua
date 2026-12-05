-- The game's script entry point, run once by engine/ui/ui.cpp after the
-- engine is up. Everything the UI does is decided here and in the modules it
-- loads; C++ only routes input and calls the `game` hooks below.
--
-- Available: the `engine` module (engine/ui/script_api.h) and RmlUi's Lua
-- API (`rmlui`, documents, elements, events).

package.path = "game/scripts/?.lua;" .. package.path

local FONTS = {
	"third_party/RmlUi/Samples/assets/LatoLatin-Regular.ttf",
	"third_party/RmlUi/Samples/assets/LatoLatin-Bold.ttf",
	"third_party/RmlUi/Samples/assets/LatoLatin-Italic.ttf",
	"third_party/RmlUi/Samples/assets/RobotoMono-Regular.ttf",
}
for _, f in ipairs(FONTS) do
	if not rmlui:LoadFontFace(f) then engine.log("could not load font " .. f) end
end

local settings = require("settings")
require("hud")
require("craft")        -- before the inventory: its document holds the craft list
require("inventory")
require("journal")
require("build")        -- the hammer's menu: what is PLACED, never made
require("menu")
require("tuning")
require("perf")          -- F2: where the frame went

local ctx = rmlui.contexts["main"]

game = {}

-- Esc, F1, F2, `, Tab, J, 1-9 and the right and middle mouse buttons reach here
-- before anything else sees them (engine/ui/ui.cpp). Return true to consume
-- the key; the buttons then never reach the window's own bindings.
function game.on_key(name)
	if name == "escape" then
		if build.is_open() then build.close()
		elseif journal.is_open() then journal.close()
		elseif inventory.is_open() then inventory.close()
		elseif menu.is_open() then menu.back()
		else menu.open() end
		return true
	elseif name == "f1" or name == "grave" then
		tuning.toggle()
		return true
	elseif name == "f2" then
		-- The frame budget panel. It MEASURES while it is up (the GPU
		-- profiler's barriers are not free), so it is a toggle and not
		-- something that is always on.
		perf.toggle()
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
	if name == "tab" then
		if journal.is_open() then journal.close() end
		if build.is_open() then build.close(false) end
		inventory.toggle()
		return true
	end
	if name == "j" then
		if inventory.is_open() then inventory.close(false) end
		if build.is_open() then build.close(false) end
		journal.toggle()
		return true
	end
	local n = tonumber(name)
	if n and n >= 1 and n <= 8 then
		engine.use_slot(n)
		if inventory.is_open() then inventory.refresh() end
		return true
	end
	return false
end

-- Every frame, on the wall clock (it runs while paused).
function game.on_update(dt)
	tuning.update(dt)
	perf.update(dt)
	menu.update()
	if menu.is_open() and inventory.is_open() then inventory.close(false) end
	if menu.is_open() and journal.is_open() then journal.close(false) end
	if menu.is_open() and build.is_open() then build.close(false) end
	inventory.update()
	journal.update()
	build.update()
	hud.update(menu.is_open())
end

-- First, so the menu and the panel draw over it.
hud.init(ctx)
inventory.init(ctx)
journal.init(ctx)
build.init(ctx)
if not menu.init(ctx) then error("the pause menu did not load") end
tuning.init(ctx)
perf.init(ctx)
settings.apply(settings.load())
engine.log("game scripts up")
