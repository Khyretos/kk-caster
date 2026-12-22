#!/bin/sh
# Makes the release of a tag on GitHub, with its notes and files. Running it again repairs it.
#   GH_TOKEN=... tools/release-github.sh v2.0.0 dist [owner/repository]
set -eu
tag=$1
dist=$2
repo=${3:-${GH_REPO:-Khyretos/kk-caster}}
notes="$(dirname "$0")/../docs/releases/$tag.md"
api="https://api.github.com/repos/$repo/releases"
ask() { curl -fsSL -H "Authorization: Bearer $GH_TOKEN" -H "Accept: application/vnd.github+json" "$@"; }

body=$(python3 -c 'import json,sys; print(json.dumps({"tag_name": sys.argv[1], "name": "KK Caster " + sys.argv[1], "body": open(sys.argv[2]).read()}))' "$tag" "$notes")
release=$(ask "$api/tags/$tag" 2>/dev/null) || release=$(ask -d "$body" "$api")
id=$(echo "$release" | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
for file in "$dist"/KK-Caster-* "$dist"/SHA256SUMS; do
  name=$(basename "$file")
  old=$(ask "$api/$id/assets" | python3 -c 'import json,sys; print(*[a["id"] for a in json.load(sys.stdin) if a["name"] == sys.argv[1]])' "$name")
  [ -z "$old" ] || ask -X DELETE "$api/assets/$old"
  ask -H "Content-Type: application/octet-stream" --data-binary @"$file" "https://uploads.github.com/repos/$repo/releases/$id/assets?name=$name" >/dev/null
  echo "$name"
done
