#!/usr/bin/env bash
# Add the GXDE desktop guide and GRUB UART settings to a Charlotte image package.
# Usage: bash packaging/package-with-desktop-guide.sh IMAGE.deb NEW_VERSION OUTPUT_DIR
set -euo pipefail

input=$(realpath "${1:?Provide the Linux image package}")
version=${2:?Provide the new Debian package version}
output=${3:?Provide the output directory}
repo=$(cd "$(dirname "$0")/.." && pwd)
package=$(dpkg-deb -f "$input" Package)
arch=$(dpkg-deb -f "$input" Architecture)
case $package in
    linux-image-*-charlotte-gxde*) ;;
    *) echo "Expected a Charlotte GXDE kernel image package" >&2; exit 1 ;;
esac
test "$arch" = arm64
dpkg --validate-pkgname "$package"
dpkg --validate-version "$version"
dpkg --compare-versions "$version" gt "$(dpkg-deb -f "$input" Version)"

mkdir -p "$output"
output=$(realpath "$output")
work=$(mktemp -d "$output/.charlotte-deb.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
stage=$work/package
dpkg-deb -R "$input" "$stage"
if test -e "$stage/etc/xdg/autostart/gxde-9000c-kernel-guide.desktop"; then
    echo "The input package already contains the desktop guide" >&2
    exit 1
fi

install -D -m 0644 "$repo/docs/gxde_9000c_kernel_guide_zh.pdf" \
    "$stage/usr/share/gxde-9000c-kernel/麒麟9000C主线内核使用说明.pdf"
install -D -m 0755 "$repo/packaging/gxde-desktop-guide" \
    "$stage/usr/lib/gxde-9000c-kernel/desktop-guide"
install -D -m 0644 "$repo/packaging/gxde-desktop-guide.desktop" \
    "$stage/etc/xdg/autostart/gxde-9000c-kernel-guide.desktop"
release=${package#linux-image-}
serial_config="/etc/default/grub.d/zz-${release}-serial.cfg"
board_config="/etc/default/grub.d/zz-${release}-board.cfg"
mkdir -p "$stage/etc/default/grub.d"
sed "s/@KERNEL_RELEASE@/$release/g" "$repo/packaging/gxde-charlotte-serial.cfg" \
    > "$stage$serial_config"
chmod 0644 "$stage$serial_config"
sed "s/@KERNEL_RELEASE@/$release/g" "$repo/packaging/gxde-charlotte-board.cfg" \
    > "$stage$board_config"
chmod 0644 "$stage$board_config"
printf '%s\n' /etc/xdg/autostart/gxde-9000c-kernel-guide.desktop "$serial_config" \
    "$board_config" >> "$stage/DEBIAN/conffiles"

(
    cd "$stage"
    for path in usr/share/gxde-9000c-kernel/麒麟9000C主线内核使用说明.pdf \
                usr/lib/gxde-9000c-kernel/desktop-guide; do
        md5sum -- "$path" >> DEBIAN/md5sums
    done
)
size=$(du -sk --exclude=DEBIAN "$stage" | cut -f1)
sed -i -e "s/^Version:.*/Version: $version/" \
    -e "s/^Installed-Size:.*/Installed-Size: $size/" "$stage/DEBIAN/control"
archive="${package}_${version#*:}_${arch}.deb"
dpkg-deb --root-owner-group -b "$stage" "$work/$archive"
mv -- "$work/$archive" "$output/$archive"
