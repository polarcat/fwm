local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

function get_params()
	return {
		name = "clock-dock",
		icon = nil,
		text = "0000-00-00/00 Nil 00:00",
		cmd = nil,
		bg = sys.get_color("normal-bg"),
		fg = sys.get_color("normal-fg"),
		screen = 0,
		gravity = "right-anchor",
		cmd = "fwm-script "
			.. os.getenv("FWM_HOME")
			.. "/scripts/lua/calendar.lua"
	}
end

function spawn(cmd)
	sys.spawn(cmd)
end

function start(fd)
	local fg = sys.get_color("normal-fg")
	local date = os.date("%Y-%m-%d/%W %a %H:%M")

	sys.write_fd(fd, "" .. "\t" .. fg .. "\t" .. date)

	while true do
		date = os.date("%Y-%m-%d/%W %a %H:%M")
		sys.write_fd(fd, "" .. "\t" .. fg .. "\t" .. date)
		sys.sleep(59)
	end
end
