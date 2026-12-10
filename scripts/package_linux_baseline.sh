#!/bin/sh
# Executed inside the Ubuntu 26.04 builder, never against the host's libraries.
set -eu
TASK_WORK=/work
export RUNNER_TEMP="$TASK_WORK"
python3 scripts/build_ffmpeg_linux.py "$TASK_WORK/ffmpeg"
export PKG_CONFIG_PATH="$TASK_WORK/ffmpeg/lib/pkgconfig"
export LD_LIBRARY_PATH="$TASK_WORK/ffmpeg/lib"
python3 scripts/build_tiff_linux.py "$TASK_WORK/tiff-no-jbig"
export NYXMAP_TIFF_PREFIX="$TASK_WORK/tiff-no-jbig"
python3 scripts/linux_qt_plugins.py "$(/usr/lib/qt6/bin/qmake -query QT_INSTALL_PLUGINS)"
cmake -S . -B "$TASK_WORK/build" -DCMAKE_BUILD_TYPE=Release -DNYXMAP_TESTS=ON -DNYXMAP_BUNDLE_RUNTIMES=OFF
cmake --build "$TASK_WORK/build" --target NyxMap nyxmap_tests -j4
if ! xvfb-run -a ctest --test-dir "$TASK_WORK/build" --output-on-failure --timeout 300 -R '^(scene3d|video|golden|timeline_repeat|emergency_stop|recall_integrity)$'; then
    # Each failed test again under gdb: where it crashed
    for name in $(sed -n 's/^[0-9]*:\(.*\)$/\1/p' "$TASK_WORK"/build/Testing/Temporary/LastTestsFailed*.log | sort -u); do
        command=$(ctest --test-dir "$TASK_WORK/build" -N -V -R "^${name}\$" | sed -n 's/^.*Test command: //p')
        echo "::group::gdb $name"
        (cd "$TASK_WORK/build" && eval "timeout 600 xvfb-run -a gdb -batch -ex run -ex 'thread apply all bt 30' --args $command") || true
        echo "::endgroup::"
    done
    exit 1
fi
python3 third_party/pxs-av/scripts/build_omt.py "$TASK_WORK/omt"
python3 third_party/pxs-av/scripts/fetch_ndi.py --accept-ndi-sdk-license "$TASK_WORK/ndi"
{
    cat /etc/os-release
    dpkg-query -W -f='${Package} ${Version}\n' qt6-base-dev qt6-multimedia-dev qt6-svg-dev qt6-webengine-dev libasound2-dev cmake gcc
} > deps-linux.txt
python3 scripts/package_linux.py "$TASK_WORK/build" "$TASK_WORK/ffmpeg" "$TASK_WORK/omt" "$TASK_WORK/ndi" /workspace/dist
