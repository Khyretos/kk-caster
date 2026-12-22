#!/bin/sh
# Makes the downloads in dist/. Needs only Docker.
#   packaging/build.sh linux|windows|macos ...
set -eu
cd "$(dirname "$0")/.."
for system in "${@:-linux}"; do
  docker build -f packaging/Dockerfile --target "$system" --output dist .
done
ls -l dist
