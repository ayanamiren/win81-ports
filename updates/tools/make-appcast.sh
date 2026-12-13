#!/bin/bash
# 生成并签名 Winc Win8.1 版的 appcast（updates/winc/appcast-windows.xml）。
#
# 用法：make-appcast.sh <私钥.pem> <zip> <版本> [输出文件]
#   版本：例如 0.2.991-win81.1；对应 Release 标签为 winc-v<版本>，zip 作为该 Release 的附件上传，
#   下载地址为 https://github.com/ayanamiren/win81-ports/releases/download/winc-v<版本>/<zip 文件名>。
#
# 私钥是 Ed25519 PEM（openssl genpkey -algorithm ed25519），不要放进仓库。签名方式与 Sparkle 相同：
# zip 整个文件的签名写在 enclosure 的 sparkle:edSignature；appcast 正文的签名写在末尾的
# <!-- sparkle-signatures: --> 注释里。需要 OpenSSL 3。
set -euo pipefail
KEY=${1:?私钥}; ZIP=${2:?zip}; VERSION=${3:?版本}; OUT=${4:-appcast-windows.xml}
REPO=https://github.com/ayanamiren/win81-ports
TAG=winc-v$VERSION
NAME=$(basename "$ZIP")
LENGTH=$(stat -c %s "$ZIP")
sign() { openssl pkeyutl -sign -rawin -inkey "$KEY" -in "$1" | base64 -w0; }
ZIPSIG=$(sign "$ZIP")
DATE=$(LC_ALL=C date -u "+%a, %d %b %Y %H:%M:%S +0000")
BODY=$(mktemp)
cat > "$BODY" <<XML
<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>Winc for Windows 8.1</title>
    <link>$REPO/releases</link>
    <item>
      <title>$VERSION</title>
      <sparkle:version>$VERSION</sparkle:version>
      <sparkle:shortVersionString>$VERSION</sparkle:shortVersionString>
      <pubDate>$DATE</pubDate>
      <link>$REPO/releases/tag/$TAG</link>
      <enclosure url="$REPO/releases/download/$TAG/$NAME" sparkle:os="windows" arch="x86_64" length="$LENGTH" type="application/zip" sparkle:edSignature="$ZIPSIG"/>
    </item>
  </channel>
</rss>
XML
FEEDSIG=$(sign "$BODY")
{ cat "$BODY"; printf '<!-- sparkle-signatures:\nedSignature: %s\nlength: %s\n-->\n' "$FEEDSIG" "$(stat -c %s "$BODY")"; } > "$OUT"
rm -f "$BODY"
echo "写入 $OUT（$TAG，$NAME，$LENGTH 字节）"
