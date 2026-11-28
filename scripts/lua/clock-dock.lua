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
	}
end

function spawn(cmd)
	sys.spawn(cmd)
end

function start0()
	spawn("fwm-clock -n clock-dock"
		.. " -f " .. "\"%Y-%m-%d/%W %a %H:%M\""
		.. " -bg " .. sys.get_color("normal-bg")
		.. " -fg " .. sys.get_color("normal-fg")
		.. " -fs " .. os.getenv("FWM_FONT_SIZE")
		.. " -hd " .. os.getenv("FWM_HDPI")
		.. " -vd " .. os.getenv("FWM_VDPI")
		)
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
