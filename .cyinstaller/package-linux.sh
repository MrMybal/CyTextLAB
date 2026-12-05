#!/usr/bin/env bash
# Build the Ubuntu 24.04 x86-64 Debian installer and portable tarball from one Release build.
set -euo pipefail

if [[ $# != 2 || $(uname -m) != x86_64 ]]; then
    echo "Usage on Ubuntu 24.04 x86-64: bash .cyinstaller/package-linux.sh BUILD_DIR NEW_OUTPUT_DIR" >&2
    exit 2
fi

build=$(realpath "$1")
output=$(realpath -m "$2")
[[ ! -e "$output" ]]
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
stage="$work/CyTextLab"
cmake --install "$build" --config Release --component Desktop --prefix "$stage"
version=$("$stage/bin/CyTextLab" --version)
version=${version#CyTextLab }
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
test -f "$stage/Documentation/Documentation.html"

stem="CyTextLab-$version-linux-x64"
tar -C "$work" -czf "$work/$stem-portable.tar.gz" CyTextLab
deb="$work/deb"
mkdir -p "$deb/DEBIAN" "$deb/opt" "$deb/usr/bin" "$deb/usr/share/applications" "$work/debian"
mv "$stage" "$deb/opt/CyTextLab"
ln -s /opt/CyTextLab/bin/CyTextLab "$deb/usr/bin/cytextlab"
cat > "$deb/usr/share/applications/cytextlab.desktop" <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=CyTextLab
Comment=Local text analysis and forensics
Comment[fr]=Analyse et expertise locales de textes
Exec=cytextlab %f
Terminal=false
Categories=Utility;TextTools;
DESKTOP

cat > "$work/debian/control" <<'CONTROL'
Source: cytextlab
Section: utils
Priority: optional
Maintainer: CyTextLab contributors
Standards-Version: 4.6.2

Package: cytextlab
Architecture: amd64
Description: local text analysis and forensics workbench
CONTROL

depends=$(
    cd "$work"
    binaries=(-e "$deb/opt/CyTextLab/bin/CyTextLab")
    if [[ -f "$deb/opt/CyTextLab/bin/CyTextLabNativeMCP" ]]; then
        binaries+=(-e "$deb/opt/CyTextLab/bin/CyTextLabNativeMCP")
    fi
    for plugin in "$deb/opt/CyTextLab/bin/plugins/"*.so; do
        if [[ -f "$plugin" ]]; then binaries+=(-e "$plugin"); fi
    done
    dpkg-shlibdeps -O "${binaries[@]}"
)
cat > "$deb/DEBIAN/control" <<CONTROL
Package: cytextlab
Version: $version
Architecture: amd64
Section: utils
Priority: optional
Maintainer: CyTextLab contributors
Depends: ${depends#shlibs:Depends=}, zenity
Description: local text analysis and forensics workbench
 Analyze documents, inspect Unicode, compare passages and maintain case files.
CONTROL

dpkg-deb --root-owner-group --build "$deb" "$work/$stem.deb"
mkdir -p "$(dirname "$output")"
mkdir "$output"
mv "$work/$stem.deb" "$work/$stem-portable.tar.gz" "$output/"
(cd "$output" && sha256sum "$stem.deb" "$stem-portable.tar.gz" > SHA256SUMS.txt)
