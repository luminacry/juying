#!/usr/bin/env bash
# 打 .deb：make_deb.sh <版本> <可执行文件> <输出目录>
#
# 只在 Linux（CI 的 ubuntu-latest）里跑。依赖：dpkg-deb。
set -euo pipefail

ver="${1:?用法: make_deb.sh <版本> <二进制> <输出目录>}"
bin="${2:?缺少二进制路径}"
out="${3:-dist}"
arch="${ARCH:-amd64}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
pkgdir="$(mktemp -d)"
trap 'rm -rf "$pkgdir"' EXIT

inst="$pkgdir/juying_${ver}_${arch}"
mkdir -p "$inst/DEBIAN" \
         "$inst/usr/bin" \
         "$inst/usr/share/applications" \
         "$inst/usr/share/icons/hicolor/256x256/apps" \
         "$inst/usr/share/doc/juying"

install -m 0755 "$bin" "$inst/usr/bin/juying"
install -m 0644 "$root/packaging/linux/juying.desktop" "$inst/usr/share/applications/juying.desktop"
install -m 0644 "$root/packaging/linux/juying.png" \
    "$inst/usr/share/icons/hicolor/256x256/apps/juying.png"

cat > "$inst/DEBIAN/control" <<EOF
Package: juying
Version: ${ver}
Section: video
Priority: optional
Architecture: ${arch}
Depends: libc6 (>= 2.35), libx11-6, libfreetype6, libfontconfig1, libcurl4, libjpeg-turbo8, libpng16-16
Maintainer: sudoevolve <sudoevolve@users.noreply.github.com>
Installed-Size: $(du -sk "$inst" | cut -f1)
Homepage: https://github.com/sudoevolve/juying
Description: 聚影 —— 影视聚合播放器
 聚合苹果CMS采集源，提供浏览、跨源搜索、豆瓣榜单与剧集选择，
 播放交给系统里的 VLC / mpv。
EOF

cat > "$inst/usr/share/doc/juying/copyright" <<'EOF'
聚影只做客户端聚合与播放调用，不存储、不分发任何视频内容。
采集接口由第三方站点提供，请自行确认内容来源的合规性。
EOF

mkdir -p "$out"
dpkg-deb --build --root-owner-group "$inst" "$out/juying_${ver}_${arch}.deb"
echo "deb: $out/juying_${ver}_${arch}.deb"
