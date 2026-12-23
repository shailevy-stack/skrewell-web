#!/bin/bash
# Builds Skrewell2 (Release) on this Mac, signs it with the Apple account in Xcode and uploads it to TestFlight.
# Double-click it. The log goes to testflight.log next to it; the full build output to .archive.log / .upload.log.
# (The GitHub workflow does the same on GitHub's Macs; this is for when their queue is full.)
cd "$(dirname "$0")"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PWD/.tools/xcodegen/bin:$PATH"
TEAM=$(cat team.txt 2>/dev/null | tr -d '[:space:]'); TEAM=${TEAM:-6WF3NGGX23}
BUILD=$(date +%Y%m%d%H%M)
BASE="$HOME/Library/Developer/Xcode/Archives/Skrewell2-cli"
AR="$BASE/Skrewell2-$BUILD.xcarchive"
mkdir -p "$BASE"
{
  echo "== $(date)  team $TEAM  build $BUILD  commit $(git rev-parse --short HEAD 2>/dev/null)"
  command -v xcodegen >/dev/null || { echo "error: xcodegen not found (brew install xcodegen, or put it in ios/.tools/xcodegen)"; exit 1; }
  if command -v node >/dev/null; then
    sh tests/host_test.sh > .host_test.log 2>&1 && echo "host test OK" || { echo "error: host test failed, see .host_test.log"; tail -20 .host_test.log; exit 1; }
  else echo "(host test skipped: no node on this Mac)"; fi
  xcodegen generate --quiet && echo "xcodegen OK"
  xcodebuild -project Skrewell2.xcodeproj -scheme Skrewell2 -configuration Release \
    -destination "generic/platform=iOS" -archivePath "$AR" \
    -allowProvisioningUpdates DEVELOPMENT_TEAM=$TEAM CURRENT_PROJECT_VERSION=$BUILD archive > .archive.log 2>&1
  grep -E "error:|ARCHIVE (SUCCEEDED|FAILED)" .archive.log | sort -u | head -60
  if grep -q "ARCHIVE SUCCEEDED" .archive.log; then
    cat > .ExportOptions.plist <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>method</key><string>app-store-connect</string>
  <key>destination</key><string>upload</string>
  <key>teamID</key><string>$TEAM</string>
  <key>signingStyle</key><string>automatic</string>
  <key>uploadSymbols</key><true/>
  <key>manageAppVersionAndBuildNumber</key><false/>
</dict></plist>
EOF
    echo "== uploading"
    xcodebuild -exportArchive -archivePath "$AR" -exportOptionsPlist .ExportOptions.plist \
      -exportPath "$BASE/export-$BUILD" -allowProvisioningUpdates > .upload.log 2>&1
    grep -iE "error|upload succeeded|uploaded|EXPORT (SUCCEEDED|FAILED)" .upload.log | sort -u | head -40
  fi
} > testflight.log 2>&1
echo done >> testflight.log
