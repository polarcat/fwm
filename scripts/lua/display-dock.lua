local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

local icon_ = ""
local name_ = "display-dock"

function get_params()
	return {
		name = name_,
		icon = icon_,
		text = nil,
		cmd = "fwm-script "
			.. os.getenv("FWM_HOME")
			.. "/scripts/lua/display-menu.lua",
		bg = sys.get_color("normal-bg"),
		fg = sys.get_color("normal-fg"),
		control = os.getenv("FWM_ENV") .. "/docks/" .. name_,
		screen = 0,
		gravity = "left-gravity",
	}
end

function spawn(cmd)
	sys.spawn(cmd)
end

function start()
	return
end
