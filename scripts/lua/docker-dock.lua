local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

local icon_ = ""
local cmd_ = os.getenv("FWM_HOME") .. "/tmp/restart-docker-network.sh"

local script_ = [[
#!/bin/sh

restart_network()
{
	local id=$1

	docker network ls 2>/dev/null | while read net_id name rest; do

	case "$net_id" in
	*NETWORK*)
		continue
		;;
	*)
		case "$name" in
		host|none)
			continue
			;;
		esac

		docker network disconnect $net_id $id 2>/dev/null
		docker network connect $net_id $id 2>/dev/null
		;;
	esac

	done
}

docker container ls | while read id rest; do
	case "$id" in
	*CONTAINER*)
		continue
		;;
	*)
		restart_network $id
		;;
	esac
done
]]

function get_params()
	return {
		name = "docker-dock",
		icon = icon_,
		text = nil,
		cmd = cmd_,
		bg = sys.get_color("normal-bg"),
		fg = sys.get_color("normal-fg"),
	}
end

function spawn(cmd)
	sys.spawn("sh " .. cmd)
end

function start(fd)
	local file, err = io.open(cmd_, "w")
	if not file then
		error("Could not open file '" .. cmd .. "': " .. err)
	end

	file:write(script_)
	file:close()

	return
end
