#!/bin/sh
# Runs in the container, see build.sh. Creates Linux/build/LGTV_Companion-VERSION-x86_64.AppImage
set -eu
VERSION=$1
cd /src/Linux
APP=$(mktemp -d)/AppDir
SHARE=$APP/usr/share/lgtv-companion
mkdir -p "$SHARE" "$APP/usr/bin"
cp build/lgtv-companiond build/lgtvcli "$APP/usr/bin/"
cp -r install.sh packaging appimage/setup.sh "$SHARE/"
cp ../LICENSE "$SHARE/"
sed 's|^Exec=.*|Exec=lgtv-companion|' packaging/lgtv-companion.desktop > /tmp/lgtv-companion.desktop
export QMAKE=/usr/bin/qmake6 EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqwayland-egl.so;libqoffscreen.so" EXTRA_QT_MODULES="waylandcompositor;svg"
/tools/linuxdeploy/AppRun --appdir "$APP" --executable build/lgtv-companion --desktop-file /tmp/lgtv-companion.desktop \
	--icon-file packaging/lgtv-companion.png --custom-apprun appimage/AppRun --plugin qt
# The service must be the same file as the one that gets installed
cp build/lgtv-companiond build/lgtvcli "$APP/usr/bin/"
ARCH=x86_64 /tools/appimagetool/AppRun --runtime-file /tools/runtime --no-appstream "$APP" "build/LGTV_Companion-$VERSION-x86_64.AppImage"
