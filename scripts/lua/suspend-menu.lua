local suspend = {}

local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

--------------------------------------------------------------------------------
--
-- Local functions.
--
--------------------------------------------------------------------------------

-- Lock the screen and suspend or hibernate only once xscreensaver reports
-- that the screen is locked: no guessing how long locking takes. @ACTION@ is
-- "suspend" or "hibernate".
local sleep_script = [[
#!/bin/sh

log="$FWM_HOME/tmp/@ACTION@.log"
fifo="$FWM_HOME/tmp/@ACTION@.fifo"
timeout=10 # only if xscreensaver never reports lock, i.e. something is broken

sleep_now() {
	exec sudo pm-@ACTION@ >"$log" 2>&1
}

abort() {
	echo "not doing @ACTION@: $*" >"$log"
	exit 1
}

# xscreensaver is started with the session, lock-dock depends on it as well
if ! status=$(xscreensaver-command -time 2>&1); then
	abort "xscreensaver is not running: $status"
fi

case "$status" in
*"locked since"*) sleep_now ;; # no LOCK event would come
esac

# start watching before locking so LOCK event can not be missed
rm -f "$fifo"
mkfifo "$fifo" || abort "failed to create $fifo"
xscreensaver-command -watch >"$fifo" 2>/dev/null &
watch=$!
exec 3<"$fifo"
rm -f "$fifo"

(
	trap 'kill "$nap" 2>/dev/null; exit 0' TERM
	sleep "$timeout" &
	nap=$!
	wait "$nap" && kill "$watch" 2>/dev/null
) >/dev/null 2>&1 &
timer=$!

locked=
if xscreensaver-command -lock >/dev/null 2>&1; then
	while read -r event rest <&3; do
		if [ "$event" = LOCK ]; then
			locked=1
			break
		fi
	done
fi

kill "$watch" "$timer" 2>/dev/null
exec 3<&-

# the watcher may have started too late to see the event, check state
if [ -z "$locked" ]; then
	case "$(xscreensaver-command -time 2>&1)" in
	*"locked since"*) locked=1 ;;
	esac
fi

[ -n "$locked" ] || abort "screen was not locked"
sleep_now
]]

local function show_menu(menu)
	local menu_items = {
		"\a\t\n",
		"\n",
		"\a\tsuspend system\n",
		"\a\thibernate system\n",
		"\a\tcancel\n",
	}

	local text = menu.run(sys.config, menu_items)
	if not text then
		return
	end

	local fields = {}
	for field in text:gmatch("[^\t\n]+") do
		fields[#fields + 1] = field
	end

	local path
	local script

	if not fields then
		return
	elseif fields[2] == "suspend system" then
		path = os.getenv("FWM_HOME") .. "/tmp/suspend.sh"
		script = sleep_script:gsub("@ACTION@", "suspend")
	elseif fields[2] == "hibernate system" then
		path = os.getenv("FWM_HOME") .. "/tmp/hibernate.sh"
		script = sleep_script:gsub("@ACTION@", "hibernate")
	else
		return
	end

	local file, err = io.open(path, "w")
	if not file then
		error("Could not open file '" .. path .. "': " .. err)
	end

	file:write(script)
	file:close()

	sys.run("/bin/sh " .. path)
end

--------------------------------------------------------------------------------
--
-- Public API.
--
--------------------------------------------------------------------------------

-- As a submenu.
function suspend.start_menu(menu)
	show_menu(menu)
end

-- As a standalone menu.
function start()
	show_menu(sys.load_library("menulib-lua"))
end

return suspend
