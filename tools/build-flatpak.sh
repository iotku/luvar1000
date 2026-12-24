#!/usr/bin/env bash
# Builds the Flatpak, with Wine and the component worker in it, as build-flatpak/<id>.flatpak.
# Needs flatpak, flatpak-builder and the output of tools/build-worker.sh. It installs the runtime
# and build kit from Flathub for the current user, about 6 GB on disk.
# usage: tools/build-flatpak.sh [option for flatpak-builder...], such as --install
set -euo pipefail

cd "$(dirname "$0")/.."
for f in x64/luvar-worker64.exe x64/shared.dll Win32/luvar-worker32.exe Win32/shared.dll; do
  [[ -e worker/build/$f ]] || { echo "error: worker/build/$f is missing. Run tools/build-worker.sh first." >&2; exit 1; }
done
id=io.github.iotku.luvar1000 out=build-flatpak
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --force-clean --ccache --default-branch=stable --install-deps-from=flathub "$@" \
  --state-dir=$out/state --repo=$out/repo $out/app packaging/flatpak/$id.yml
flatpak build-bundle --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo $out/repo $out/$id.flatpak $id stable # takes some minutes
ls -lh $out/$id.flatpak
