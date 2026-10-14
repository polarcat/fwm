local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

local icon_ = ""

function get_params()
	return {
		name = "lock-dock",
		icon = icon_,
		text = nil,
		cmd = "xscreensaver-command -lock",
		bg = sys.get_color("normal-bg"),
		fg = sys.get_color("normal-fg"),
		screen = 0,
		gravity = "right-anchor",
	}
end

function spawn(cmd)
	sys.spawn(cmd)
end

function start(fd)
	local pipe = io.popen("xscreensaver-command -watch", "r")
	if not pipe then
		print("[lock-dock] Failed to start 'xscreensaver-command'")
		return
	end

	print("[lock-dock] Monitor xscreensaver")
	for msg in pipe:lines() do
		if msg:match("LOCK*") then
			sys.run_wm_cmd("screen-locked")
		elseif msg:match("UNBLANK*") then
			sys.run_wm_cmd("screen-unlocked")
		end
	end

	pipe:close()
end
