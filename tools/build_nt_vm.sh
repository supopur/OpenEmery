#!/bin/sh
# Builds the Windows installer on a Windows machine over SSH and copies it back.
# Usage: OE_WIN_VM=user@host tools/build_nt_vm.sh [output folder]
# Sends the committed files of the current HEAD; it does not pull.
set -eu
vm="${OE_WIN_VM:?set OE_WIN_VM=user@host}"
out="${1:-$HOME/Desktop/vm}"
cd "$(dirname "$0")/.."
git archive HEAD | ssh "$vm" 'tar -xmf - -C oe\installer'
ssh "$vm" 'call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" && cd oe\installer && cmake --preset check && cmake --build --preset check --target oe-windows-installer'
mkdir -p "$out"
scp "$vm:oe/installer/build/check/OpenEmery-*-win64-setup.exe" "$out/"
