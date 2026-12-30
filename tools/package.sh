#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
arch=${1:-x86_64}
tools/build.sh "$arch"
. "${AIROS_SDK:-/data1/airos/sdk}/$arch/env.sh"
out=$PWD/build/$arch
stage=$out/stage
if [[ -d $stage ]]; then "$TOOLS/rm_attrs" -rf "$stage"; fi
touch "$out/start"
sleep .05
mkdir -p "$stage"/{apps,data/deskbar/menu/Applications,documentation/packages/airmesh} artifacts
cp "$out/airMesh" "$stage/apps/"
cp LICENSE NOTICE assets/Apache-2.0.txt "$stage/documentation/packages/airmesh/"
ln -s ../../../../apps/airMesh "$stage/data/deskbar/menu/Applications/airMesh"
"$TOOLS/resattr/resattr" -O -o "$stage/apps/airMesh" "$out/airMesh.rsrc"
(cd "$stage" && "$TOOLS/mimeset" --all -f --mimedb data/mime_db --mimedb "$MIMEDB" apps/airMesh)
cat > "$stage/.PackageInfo" <<INFO
name airmesh
version 0.1.0-1
architecture $arch
summary "MeshCore companion for air/OS"
description "Chat over a MeshCore radio via Bluetooth LE, USB serial or TCP."
vendor "air/OS"
packager "air/OS contributors"
copyrights { "2026 air/OS contributors" "2026 Haiku, Inc." "Pictogrammers" }
licenses { "MIT" "Apache v2" }
provides {
	airmesh = 0.1.0
	app:airmesh = 0.1.0
}
requires {
	haiku >= r1~beta6_hrev60207_5095
	lib:libcrypto >= 3
}
INFO
# Drop emulated attributes left on reused inodes by previous SDK builds.
while IFS= read -r -d '' entry; do
	dir=$ATTRS/$(stat -c %i "$entry")
	if [[ -L $entry ]]; then dir=$ATTRS/symlink-$(stat -c %i "$entry"); fi
	if [[ -d $dir ]]; then
		find "$dir" -mindepth 1 ! -newer "$out/start" -delete
	fi
done < <(find "$stage" -print0)
"$TOOLS/package/package" create -q -C "$stage" "artifacts/airmesh-0.1.0-1-$arch.hpkg"
