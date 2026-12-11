#!/usr/bin/env bash
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
qemu="$here/.qemu-src"
build="$here/.build"
mkdir -p "$build/tmp"
export TMPDIR="$build/tmp"
python="${QEMU_PYTHON:-python3}"
seed="${QEMU_SEED:-$here/../delugemu/qemu}"

# QEMU's shallow source checkout may omit Meson subprojects. An optional local
# seed avoids network fetches; a fresh public checkout can fetch them itself.
for name in dtc keycodemapdb berkeley-softfloat-3 berkeley-testfloat-3; do
    if [[ ! -f "$qemu/subprojects/$name/meson.build" && \
          ! -f "$qemu/subprojects/$name/README" ]]; then
        if [[ -d "$seed/subprojects/$name" ]]; then
            mkdir -p "$qemu/subprojects/$name"
            cp -R "$seed/subprojects/$name/." "$qemu/subprojects/$name/"
        fi
    fi
done

# QEMU's configure installs Python build dependencies when missing. For an
# offline workspace, copy the already installed packages from the local
# Delugemu build into this repository's ignored build directory. The copy is
# independent of that checkout and never writes into it.
if ! "$python" -c 'import mesonbuild, qemu.qmp, pycotap, setuptools' 2>/dev/null &&
   [[ -x "$seed/build/pyvenv/bin/python3" ]]; then
    seed_python="$seed/build/pyvenv/bin/python3"
    python="$seed_python"
    pyver="$($python -c 'import sys; print(f"python{sys.version_info.major}.{sys.version_info.minor}")')"
    source_site="$seed/build/pyvenv/lib/$pyver/site-packages"
    local_site="$build/python-site/$pyver/site-packages"
    if [[ ! -d "$local_site" ]]; then
        mkdir -p "$(dirname "$local_site")"
        cp -R "$source_site" "$local_site"
    fi
    export PYTHONPATH="$local_site${PYTHONPATH:+:$PYTHONPATH}"
    "$python" -c 'import mesonbuild, qemu.qmp, pycotap, setuptools'
fi

cd "$qemu"
if [[ ! -f build/build.ninja ]]; then
    ./configure --python="$python" --target-list=arm-softmmu --disable-docs --disable-werror
fi
make -C build -j4 qemu-system-arm
