-- The frame budget panel (game/ui/perf.rml, F2): where the frame's time
-- went, live, over the running game.
--
-- C++ ROUTES, LUA DECIDES, as everywhere else here: the engine measures and
-- hands over a list of passes with their times and a handful of counters,
-- and what is SHOWN -- the order, the bars, which rows are called hot, how
-- the two totals are worded -- is decided here. A new pass marked in the
-- renderer appears in this list with no change to this file.
--
-- IT COSTS SOMETHING, so it is off until asked for: a per-pass breakdown
-- needs a barrier between every pass and those barriers serialise the
-- frame. `engine.set_frame_stats(on)` is what turns the measurement on, and
-- the panel prints both totals so the cost of measuring is on screen beside
-- the thing being measured.

perf = {}

local doc
local shown = false
local since = 0

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

function perf.init(ctx)
	doc = ctx:LoadDocument("game/ui/perf.rml")
	if not doc then
		engine.log("perf: could not load game/ui/perf.rml")
		return false
	end
	doc:Hide()
	return true
end

function perf.is_shown() return shown end

function perf.toggle()
	if not doc then return end
	shown = not shown
	engine.set_frame_stats(shown)
	if shown then
		doc:Show()
		doc:PullToFront()
		perf.refresh()
	else
		doc:Hide()
	end
end

function perf.raise()
	if shown and doc then doc:PullToFront() end
end

function perf.refresh()
	if not doc then return end
	local s = engine.frame_stats()
	if not s then return end

	-- THE TWO TOTALS, and the frame budget they are against. 16.7 ms is
	-- 60 Hz: the number anyone reading this panel is really asking about.
	local budget = 16.67
	local share = (s.gpu_ms or 0) / budget * 100.0
	doc:GetElementById("totals").inner_rml = string.format(
		"GPU <em>%.2f ms</em> &nbsp; CPU+GPU wall <em>%.2f ms</em> &nbsp; %.0f%% of a 60 Hz frame",
		s.gpu_ms or 0, s.cpu_ms or 0, share)
	doc:GetElementById("note").inner_rml = string.format(
		"Passes below are measured SERIALISED (%.2f ms a frame that way, against %.2f as it " ..
		"really runs): a breakdown needs a barrier between every pass. Averaged over %d frames; " ..
		"the two halves alternate.",
		s.serial_ms or 0, s.gpu_ms or 0, s.frames or 0)

	-- LARGEST FIRST. The engine hands them over in the order they ran,
	-- which is what a report wants and not what an eye wants: the question
	-- here is "what is expensive", so the answer goes at the top.
	local passes = {}
	for _, p in ipairs(s.passes or {}) do
		if p.ms and p.ms > 0.004 then passes[#passes + 1] = p end
	end
	table.sort(passes, function(a, b) return a.ms > b.ms end)

	local widest = 0
	for _, p in ipairs(passes) do if p.ms > widest then widest = p.ms end end
	if widest <= 0 then widest = 1 end

	local rows = {}
	local shown_n = 0
	for _, p in ipairs(passes) do
		shown_n = shown_n + 1
		if shown_n > 22 then break end
		-- A bar in dp, against the longest pass rather than against the
		-- frame: the point is which pass is biggest, and against a 16 ms
		-- budget every bar in a fast frame is a sliver.
		local w = math.max(2, math.floor(p.ms / widest * 150))
		local hot = (p.ms / widest) > 0.5 and " hot" or ""
		rows[#rows + 1] = string.format(
			'<div class="row%s"><span class="ms">%.3f</span><span class="bar" style="width: %ddp;"></span><span class="nm">%s</span></div>',
			hot, p.ms, w, esc(p.name))
	end
	if #rows == 0 then
		rows[1] = '<div class="row"><span class="nm">measuring...</span></div>'
	end
	doc:GetElementById("passes").inner_rml = table.concat(rows)

	local cs = {}
	for _, c in ipairs(s.counters or {}) do
		cs[#cs + 1] = string.format('<div><span class="k">%s:</span> %s</div>',
			esc(c.name), esc(c.value))
	end
	doc:GetElementById("counters").inner_rml = table.concat(cs)
end

function perf.update(dt)
	if not shown then return end
	-- The engine only refreshes its own numbers once a window (about three
	-- quarters of a second), so re-laying this out every frame would be
	-- RmlUi work for nothing.
	since = since + (dt or 0)
	if since >= 0.25 then
		since = 0
		perf.refresh()
	end
end
