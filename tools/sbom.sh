#!/bin/sh
# 從編譯結果產生 SBOM，輸出到 stdout。
# 用法：sbom.sh <exe> <linker map> <版本> <工具前綴> <full|embed|list>
#   full   CycloneDX 1.6 JSON，含 exe 的 SHA-256
#   embed  同上但沒有 SHA-256（內嵌在 exe 裡，無法包含自己的雜湊值）
#   list   給人看的元件清單
set -eu
exe=$1 map=$2 version=$3 cross=$4 mode=$5

repo=marktsai0316/hbservice
gcc_version=$("${cross}gcc" -dumpfullversion | tr -d '\r')
mingw_version=$(printf '#include <_mingw.h>\nHB __MINGW64_VERSION_STR\n' |
    "${cross}gcc" -E -P - | sed -n 's/^HB //p' | tr -d '" \r')
sha256=$(sha256sum < "$exe" | cut -d' ' -f1)
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    timestamp=$(date -u -d "@$SOURCE_DATE_EPOCH" +%Y-%m-%dT%H:%M:%SZ)
else
    timestamp=$(date -u +%Y-%m-%dT%H:%M:%SZ)
fi
if [ -z "$gcc_version" ] || [ -z "$mingw_version" ] || [ -z "$sha256" ]; then
    echo "sbom.sh: 無法取得工具版本或雜湊值" >&2
    exit 1
fi

app_ref="pkg:github/$repo@v$version"
components='' refs='' static_list='' dll_list=''
nl='
'

add() { # <bom-ref> <component JSON>
    components="$components${components:+,}
    $2"
    refs="$refs${refs:+, }\"$1\""
}

add_static() { # <purl> <名稱> <版本> <供應者> <網址> <licenses 內容>
    static_list="$static_list  $2 $3$nl"
    add "$1" "{ \"type\": \"library\", \"bom-ref\": \"$1\", \"supplier\": { \"name\": \"$4\", \"url\": [\"$5\"] }, \"name\": \"$2\", \"version\": \"$3\", \"licenses\": [$6], \"purl\": \"$1\", \"properties\": [{ \"name\": \"hbservice:linkage\", \"value\": \"static\" }] }"
}

# Windows 內建 DLL：不隨程式散布，版本取決於執行的電腦
add_dll() { # <DLL 名稱> <連結方式>
    dll_list="$dll_list  $1$nl"
    add "windows:$1" "{ \"type\": \"library\", \"bom-ref\": \"windows:$1\", \"supplier\": { \"name\": \"Microsoft Corporation\" }, \"name\": \"$1\", \"description\": \"Windows system DLL, not distributed; version depends on the host\", \"properties\": [{ \"name\": \"hbservice:linkage\", \"value\": \"$2\" }] }"
}

# 靜態連結：linker map 有列出的才算
linked() { grep -q "$1\.a(" "$map"; }

add_static "pkg:generic/mingw-w64@$mingw_version" mingw-w64-runtime "$mingw_version" \
    "MinGW-w64 project" "https://www.mingw-w64.org/" \
    '{ "license": { "name": "MinGW-w64 runtime license (ZPL-2.1 and others)" } }'
if linked libgcc; then
    add_static "pkg:generic/libgcc@$gcc_version" libgcc "$gcc_version" \
        "GNU Project" "https://gcc.gnu.org/" \
        '{ "expression": "GPL-3.0-or-later WITH GCC-exception-3.1" }'
fi
if linked libwinpthread; then
    add_static "pkg:generic/winpthreads@$mingw_version" winpthreads "$mingw_version" \
        "MinGW-w64 project" "https://www.mingw-w64.org/" \
        '{ "license": { "name": "winpthreads license (MIT and BSD-3-Clause)" } }'
fi

dlls=$("${cross}objdump" -p "$exe" | tr -d '\r' | sed -n 's/.*DLL Name: //p' |
    tr '[:upper:]' '[:lower:]' | sort -u)
if [ -z "$dlls" ]; then
    echo "sbom.sh: 讀不到匯入的 DLL" >&2
    exit 1
fi
for dll in $dlls; do
    add_dll "$dll" dynamic
done
add_dll dxcore.dll runtime-loaded   # usage.c 以 LoadLibraryEx 載入，匯入表看不到

if [ "$mode" = list ]; then
    printf '編進程式的第三方元件：\n%s\n使用的 Windows 內建 DLL：\n%s' "$static_list" "$dll_list"
    exit 0
fi

hashes=''
if [ "$mode" = full ]; then
    hashes="
      \"hashes\": [{ \"alg\": \"SHA-256\", \"content\": \"$sha256\" }],"
fi

cat <<JSON
{
  "\$schema": "http://cyclonedx.org/schema/bom-1.6.schema.json",
  "bomFormat": "CycloneDX",
  "specVersion": "1.6",
  "version": 1,
  "metadata": {
    "timestamp": "$timestamp",
    "lifecycles": [{ "phase": "build" }],
    "tools": { "components": [
      { "type": "application", "name": "hbservice tools/sbom.sh", "version": "$version" },
      { "type": "application", "name": "gcc", "version": "$gcc_version" }
    ] },
    "authors": [{ "name": "marktsai0316" }],
    "component": {
      "type": "application",
      "bom-ref": "$app_ref",
      "supplier": { "name": "marktsai0316" },
      "name": "hbservice",
      "version": "$version",
      "description": "Windows heartbeat service with beep and CPU/GPU/NPU usage",$hashes
      "purl": "$app_ref",
      "externalReferences": [{ "type": "vcs", "url": "https://github.com/$repo" }]
    }
  },
  "components": [$components
  ],
  "dependencies": [
    { "ref": "$app_ref", "dependsOn": [$refs] }
  ]
}
JSON
