#!/usr/bin/env bash
set -euo pipefail

WIN="${OE_WIN_HOST:-pc@172.16.113.131}"
VCVARS='C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
CURRENT_VERSION="$(sed -nE 's/^project\(OpenEmery VERSION ([0-9.]+).*/\1/p' CMakeLists.txt | head -n1)"

if [[ -n "${1:-}" ]]; then
    VERSION="$1"
elif [[ -t 0 ]]; then
    read -r -p "Version to build [${CURRENT_VERSION}]: " INPUT_VERSION
    VERSION="${INPUT_VERSION:-$CURRENT_VERSION}"
else
    VERSION="$CURRENT_VERSION"
fi

if [[ ! "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Invalid version '$VERSION' (expected X.Y.Z)" >&2
    exit 1
fi

if [[ "$VERSION" != "$CURRENT_VERSION" ]]; then
    sed -i -E "s/^(project\(OpenEmery VERSION )[0-9.]+/\1${VERSION}/" CMakeLists.txt
    echo "Updated CMakeLists.txt to version ${VERSION}"
fi

if [[ -t 0 ]]; then
    read -r -p "Create git tag v${VERSION}? [y/N]: " DO_TAG
    if [[ "$DO_TAG" =~ ^[Yy]$ ]]; then
        if ! git diff --quiet -- CMakeLists.txt; then
            git add CMakeLists.txt
            git commit -m "Version ${VERSION}"
        fi
        git tag -f "v${VERSION}"
        echo "Tagged v${VERSION} (run 'git push origin main v${VERSION}' to publish)"
    fi
fi

INSTALLER="OpenEmery-${VERSION}-alpha.1-win64-setup.exe"

echo "Syncing sources to ${WIN}:oe\\installer..."
git archive HEAD | ssh "$WIN" 'tar -xmf - -C oe\installer'
if ! git diff --quiet -- CMakeLists.txt; then
    tar -cf - CMakeLists.txt | ssh "$WIN" 'tar -xmf - -C oe\installer'
fi

echo "Building ${INSTALLER} on ${WIN}..."
ssh "$WIN" "call \"${VCVARS}\" && cd oe\\installer && cmake --preset check -DCMAKE_BUILD_TYPE=Release -DOE_BUILD_EDITOR=ON -DOE_WINDOWS_PREVIEW=ON -DOE_WARNINGS_AS_ERRORS=ON && cmake --build --preset check --target oe-windows-installer"

mkdir -p "$HOME/Desktop/vm"
scp "${WIN}:oe/installer/build/check/${INSTALLER}" "$HOME/Desktop/vm/${INSTALLER}"
ls -lh "$HOME/Desktop/vm/${INSTALLER}"
