sw_vers -productVersion; uname -m; if [ "$(uname -m)" = arm64 ] && [ $1 = x86-64 ]; then /usr/sbin/softwareupdate --install-rosetta --agree-to-license | tail -1; fi
R=$PWD/AL; S=$R/FS-UAE/System/FS-UAE-3; mkdir -p $S $R/FS-UAE/Cache/run1
printf '[fs-uae]\n' > $R/FS-UAE/Portable.ini
printf '[fs-uae]\namiga_model = A500\nkickstart_file = internal\nfullscreen = 0\n' > $R/t.fs-uae
tar xJf Launcher-3.3_macOS_$1.tar.xz -C $S || exit 1
hdiutil attach -nobrowse -mountpoint /tmp/dm core-$1.dmg >/dev/null || exit 1
cp -R "$(find /tmp/dm -maxdepth 3 -name 'FS-UAE 3.app' | head -1)" $S/
A="$S/FS-UAE Launcher.app"
try() {
  echo "=== $1"; cd $R
  FS_GAMESYS_RUN_DIR=FS-UAE/Cache/run1 "$A/Contents/MacOS/fs-uae-launcher" $R/t.fs-uae > /tmp/l.txt 2>&1 & L=$!
  ok=no; for i in $(seq 60); do sleep 1; if pgrep -f 'FS-UAE 3.app/Contents/MacOS/fs-uae ' >/dev/null; then ok=yes; break; fi; kill -0 $L 2>/dev/null || break; done
  echo "fs-uae started: $ok after $i s"; sleep 8; pgrep -fl 'fs-uae' | cut -c1-160
  lsof -p $L 2>/dev/null | grep -c PyQt6 
  pkill -f 'FS-UAE 3.app/Contents/MacOS/fs-uae '; sleep 6
  if kill -0 $L 2>/dev/null; then echo "launcher still open"; kill $L; else echo "launcher closed by itself"; fi
  grep -E 'Exception|Traceback|Error|dyld|Library not' /tmp/l.txt | head -12
  [ $ok = yes ]; }
try "as unpacked"; r1=$?
/usr/bin/codesign -v "$A" 2>&1 | head -3
/usr/bin/codesign --force --deep -s - "$A" 2>&1 | tail -3
/usr/bin/codesign -v --deep --strict "$A" 2>&1 | tail -5; echo "signature check: ${PIPESTATUS[0]}"
try "signed again as AmigaLive does it"; r2=$?
tail -5 /tmp/l.txt
echo "RESULT $1 unpacked=$r1 signed=$r2"
[ $r1 = 0 ] && [ $r2 = 0 ]
