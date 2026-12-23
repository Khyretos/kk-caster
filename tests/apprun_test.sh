#!/bin/sh
# The start script of the AppImage: which folders does the program look for libraries in?
#   tests/apprun_test.sh packaging/AppRun
app=$(mktemp -d)
trap 'rm -rf "$app"' EXIT
mkdir -p "$app/usr/bin/host-first/libc.so.6" "$app/usr/bin/host-first/libmissing-here.so.1"
cp "$1" "$app/AppRun"
printf '#!/bin/sh\nprintf "%%s" "${LD_LIBRARY_PATH-none}"\n' >"$app/usr/bin/kk-caster"
chmod +x "$app/AppRun" "$app/usr/bin/kk-caster"
here=$(readlink -f "$app")/usr/bin/host-first/libmissing-here.so.1
failed=0
check() {  # what it should be, what it was
  if [ "$1" = "$2" ]; then echo "ok   $2"; else echo "FAIL $2, not $1"; failed=1; fi
}
check "$here" "$(env -u LD_LIBRARY_PATH "$app/AppRun")"
check "$here" "$(LD_LIBRARY_PATH= "$app/AppRun")"
check "/a b:/c:$here" "$(LD_LIBRARY_PATH=':/a b::/c:' "$app/AppRun")"
rm -r "$here"  # this computer has everything
check none "$(env -u LD_LIBRARY_PATH "$app/AppRun")"
check none "$(LD_LIBRARY_PATH=: "$app/AppRun")"
check "/*" "$(LD_LIBRARY_PATH='/*:' "$app/AppRun")"
exit $failed
