#!/bin/zsh
# Builds "Sanjith Motion Blur.plugin" into build/. Usage: ./build.sh [install]
set -e
cd "${0:A:h}"
SDK=sdk/AfterEffectsSDK/Examples
NAME="Sanjith Motion Blur"
OUT="build/$NAME.plugin"
INC=(-I$SDK/Headers -I$SDK/Headers/SP -I$SDK/Headers/adobesdk -I$SDK/Util -I$SDK/Resources)

rm -rf "$OUT" && mkdir -p "$OUT/Contents/MacOS" "$OUT/Contents/Resources" build/obj

for f in src/MotionBlur.cpp src/flow.cpp src/gpu_smear.mm $SDK/Util/AEGP_SuiteHandler.cpp $SDK/Util/MissingSuiteError.cpp; do
  clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 -arch x86_64 -mmacosx-version-min=12.0 -fvisibility=hidden \
    "${INC[@]}" -c "$f" -o "build/obj/${f:t:r}.o"
done
clang++ -bundle -arch arm64 -arch x86_64 -mmacosx-version-min=12.0 build/obj/*.o \
  -framework CoreFoundation -framework Metal -framework Foundation -o "$OUT/Contents/MacOS/$NAME"

REZINC=(); for i in "${INC[@]}"; do REZINC+=(-i "${i#-I}"); done
Rez -d AE_OS_MAC -useDF "${REZINC[@]}" src/MotionBlurPiPL.r -o "$OUT/Contents/Resources/$NAME.rsrc"

cat > "$OUT/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleExecutable</key><string>$NAME</string>
  <key>CFBundleIdentifier</key><string>design.sanjith.motionblur</string>
  <key>CFBundleName</key><string>$NAME</string>
  <key>CFBundlePackageType</key><string>eFKT</string>
  <key>CFBundleSignature</key><string>FXTC</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
</dict></plist>
EOF
printf "eFKTFXTC" > "$OUT/Contents/PkgInfo"
codesign --force --deep -s - "$OUT"
echo "Built: $OUT"

if [[ "$1" == install ]]; then
  DEST="$HOME/Library/Application Support/Adobe/Common/Plug-ins/7.0/MediaCore"
  mkdir -p "$DEST" && rm -rf "$DEST/$NAME.plugin" && cp -R "$OUT" "$DEST/"
  echo "Installed: $DEST/$NAME.plugin"
fi
