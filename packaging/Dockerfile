# syntax=docker/dockerfile:1
# Makes the downloads for one system, with all tools inside. Use packaging/build.sh.
FROM ubuntu:24.04 AS tools
WORKDIR /src
COPY packaging/ubuntu-packages.txt /tmp/
RUN apt-get update && xargs -a /tmp/ubuntu-packages.txt apt-get install -y --no-install-recommends \
    && rm -rf /var/lib/apt/lists/*

FROM tools AS linux-build
COPY . .
RUN tools/build-appimage.sh /out

FROM tools AS windows-build
COPY . .
RUN tools/build-windows.sh /out && rm -r /out/*/

FROM crazymax/osxcross:26.5-r0-ubuntu AS osxcross
FROM tools AS macos-build
COPY --from=osxcross /osxcross /osxcross
COPY . .
RUN tools/build-macos.sh /out

FROM scratch AS linux
COPY --from=linux-build /out/ /
FROM scratch AS windows
COPY --from=windows-build /out/ /
FROM scratch AS macos
COPY --from=macos-build /out/ /
