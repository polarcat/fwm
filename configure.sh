#!/bin/sh

targets_="
fwm
fwm-cpumon
fwm-dock
fwm-rtlink
fwm-script
fwm-lock
fwm-xkb
startfwm
syslib-lua.so
menulib-lua.so
wlan-connect
wlan-progress
restart-docker-network.sh
restart-docker-network-progress.sh
"

build_target()
{
	local target=$1
	local outdir='bin'
	local src=''
	local flags="-Wall -Wunused-function -lm"
	local ft_flags=$(pkg-config --cflags --libs freetype2)
	local lua_flags=$(pkg-config --cflags --libs lua5.4)
	local xcb_flags=$(pkg-config --cflags --libs\
		xcb\
		xcb-keysyms\
		xkbcommon\
		xkbcommon-x11\
		xcb-randr\
		xcb-util\
		xcb-image\
		)

	mkdir -p lib

	case $target in
	fwm)
		flags="$flags $xcb_flags $ft_flags"
		src='src/fwm.c src/text.c'
		;;
	fwm-cpumon)
		flags="$flags $xcb_flags"
		src='src/cpumon.c'
		;;
	fwm-dock)
		flags="$flags $xcb_flags $ft_flags $lua_flags"
		src='src/dock.c src/text.c'
		;;
	fwm-rtlink)
		src='src/rtlink.c'
		;;
	fwm-xkb)
		flags="$flags $xcb_flags -lxcb-xkb"
		src='src/xkb.c'
		;;
	fwm-script)
		flags="$flags $lua_flags"
		src='src/script.c'
		;;
	menulib-lua.so)
		flags="$flags -shared -fPIC $xcb_flags $lua_flags $ft_flags"
		outdir='lib'
		src='src/menulib-lua.c src/text.c'
		;;
	syslib-lua.so)
		flags="$flags -shared -fPIC $lua_flags"
		outdir='lib'
		src='src/syslib-lua.c'
		;;
	*)
		return
		;;
	esac

	printf "\n\033[1;32m■\033[0m Build '$target'\n"
	printf "\033[2m"
	echo "|"
	echo "| gcc -o $outdir/$1 $src $flags"
	echo ""
	printf "\033[0m"

	gcc -o $outdir/$1 $src $flags ||\
	printf "\n\033[1;31m■\033[0m Failed '$target'\n\n"
}

install_keys()
{
	local keysdir=$FWM_HOME/keys

	mkdir -p $keysdir

	echo -n 'next window' > $keysdir/mod_n

	echo 'fwm-script $FWM_HOME/scripts/lua/main-menu.lua' > $keysdir/mod_m
	chmod 0700 $keysdir/mod_m

	echo 'fwm-script $FWM_HOME/scripts/lua/clipboard-menu.lua' > $keysdir/mod_v
	chmod 0700 $keysdir/mod_v

	echo 'fwm-script $FWM_HOME/scripts/lua/tags-menu.lua' > $keysdir/mod_j
	chmod 0700 $keysdir/mod_j

	echo 'fwm-lock' > $keysdir/ctrl_alt_delete
	chmod 0700 $keysdir/ctrl_alt_delete

	echo 'xterm' > $keysdir/mod_t
	chmod 0700 $keysdir/mod_t
}

install_sudoers()
{
	local bindir=/usr/sbin
	local etcdir=/etc

	printf "\n> Install system wide files [y/N]: "
	read str
	case "$str" in
	y|Y|yes|YES|Yes)
		echo
		;;
	*)
		printf "\033[2m|\n| Skipped\033[0m\n\n"
		return
	esac

	(
	echo 'Defaults env_keep += "ftp_proxy"'
	echo 'Defaults env_keep += "http_proxy"'
	echo 'Defaults env_keep += "https_proxy"'
	echo "%fwm ALL=PASSWD: ALL"
	echo "%fwm ALL=NOPASSWD: /usr/sbin/pm-hibernate, /usr/sbin/pm-suspend"
	echo "%fwm ALL=NOPASSWD: /sbin/wpa_cli scan, /sbin/wpa_cli scan_results"
	echo "%fwm ALL=NOPASSWD: /usr/sbin/iwlist *"
	echo "%fwm ALL=NOPASSWD: $bindir/brightness *"
	echo "%fwm ALL=NOPASSWD: /sbin/ifup *, /sbin/ifdown *"
	echo "%fwm ALL=NOPASSWD: $bindir/iwup *, $bindir/iwadd *, $bindir/iwdel *"
	) | sudo tee /etc/sudoers.d/fwm

	if [ -d /dev/shm ]; then
		sudo mkdir -p /dev/shm/fwm
		sudo chown -R $USER:fwm /dev/shm/fwm
	fi

	sudo cp -v\
		sbin/iwadd\
		sbin/iwup\
		sbin/iwdel\
		sbin/brightness\
		$bindir

	sudo cp -v etc/sysfs.start $etcdir
}

install_scripts()
{
	local basedir=$FWM_HOME

	cp -vr scripts $basedir
	rm -f $basedir/scripts/lua/.*.swp*
}

install_target()
{
	local basedir=$FWM_HOME
	local dir='bin'
	local target=$1

	case $target in
	*.so)
		dir='lib'
		;;
	esac

	mkdir -p $basedir/$dir

        unlink $basedir/$dir/$target 2>/dev/null
        cp -v $dir/$target $basedir/$dir
}

install_resources()
{
	local basedir=$FWM_HOME

	echo

	mkdir -p $basedir/tmp
	mkdir -p $basedir/colors
	mkdir -p $basedir/ignore
	mkdir -p $basedir/popup
	mkdir -p $basedir/etc
	mkdir -p $basedir/panel

	if [ ! -d $basedir/screens/0/tags/0 ]; then
		mkdir -p $basedir/screens/0/tags/0
	fi

	if [ ! -s $basedir/screens/0/tags/0/name ]; then
		echo "main" > $basedir/screens/0/tags/0/name
	fi

	touch $basedir/panel/top

	echo 'fwm-script $FWM_HOME/scripts/lua/main-menu.lua' > $basedir/panel/main-menu
	chmod 0700 $basedir/panel/main-menu

	echo 'fwm-script $FWM_HOME/scripts/lua/window-menu.lua' > $basedir/panel/window-menu
	chmod 0700 $basedir/panel/window-menu

	echo 'fwm-script $FWM_HOME/scripts/lua/tags-menu.lua' > $basedir/panel/panel-menu
	chmod 0700 $basedir/panel/panel-menu

	cp -v etc/xinitrc $HOME/.xinitrc-fwm
	cp -v etc/fwmrc $HOME/.fwmrc
	cp -v etc/autostart $basedir/etc/
	ln -sf $basedir/etc/autostart $basedir/etc/cleanup

	chmod 0755 $HOME/.fwmrc

	touch $basedir/ignore/wlan-progress
	touch $basedir/ignore/restart-docker-network

	touch $basedir/popup/main-menu
	touch $basedir/popup/window-menu
	touch $basedir/popup/menu
	touch $basedir/popup/popup
}

case $(basename $0) in
install.lnk)
	if [ -z "$FWM_HOME" ]; then
		printf "\n\033[2mFMW_HOME is not set\033[0m\n\n"
		exit 0
	fi

	echo
	for target in $targets_; do
		install_target $target
	done

	install_resources
	install_keys
	install_scripts
	install_sudoers

	printf "\033[1;34m"
	printf "\n■ Reminder:\n"
	printf "\033[2m"
	echo "|"
	echo "| Rename '.xinitrc-fwm' to '.xinitrc'"
	echo "| Add user to 'fwm' group"
	echo
	printf "\033[0m"

	printf "\033[2m"
	printf "\033[0m"
	;;
build.lnk)
	set -e
	for target in $targets_; do
		build_target $target
	done
	;;
*)
	ln -sf configure.sh build.lnk
	ln -sf configure.sh install.lnk

	echo
	ls -1 --color *.lnk
	printf "\n■ Use created links to build or install desired targets.\n\n"
	;;
esac
