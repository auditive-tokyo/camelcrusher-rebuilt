#!/usr/bin/env bash
set -euo pipefail

source "$(cd "$(dirname "$0")" && pwd)/camelcrusher_metadata.sh"
package="${1:?Usage: validate_macos_package.sh package.pkg build-directory}"
build_dir="${2:?Missing build directory}"
work="$(mktemp -d /tmp/camelcrusher-package-check.XXXXXX)"
trap 'rm -rf "$work"' EXIT
pkgutil --expand-full "$package" "$work/expanded"

vst2="$work/expanded/camelcrusher-vst2.pkg/Payload/Library/Audio/Plug-Ins/VST/CamelCrusher.vst"
vst3="$work/expanded/camelcrusher-vst3.pkg/Payload/Library/Audio/Plug-Ins/VST3/CamelCrusher.vst3"
au="$work/expanded/camelcrusher-au.pkg/Payload/Applications/CamelCrusher Host.app"
for bundle in "$vst2" "$vst3" "$au"; do
  test -d "$bundle"
  codesign --verify --deep --strict "$bundle"
done

# Every shipped binary must run on the oldest supported macOS. One built for a
# newer system installs without an error, but macOS refuses to launch the AU.
min_version="$(camelcrusher_metadata_value CAMELCRUSHER_MACOS_MIN_VERSION)"
binary_count=0
while IFS= read -r binary; do
  file -b "$binary" | grep -q 'Mach-O' || continue
  binary_count=$((binary_count + 1))
  built_for="$(vtool -show-build "$binary" | awk '$1 == "minos" { print $2 }' | sort -u)"
  if [[ "$built_for" != "$min_version" ]]; then
    echo "Built for macOS ${built_for:-unknown}, expected $min_version: ${binary#"$work/expanded/"}" >&2
    exit 1
  fi
done < <(find "$vst2" "$vst3" "$au" -type f)
[[ "$binary_count" -ge 5 ]] || { echo "Expected at least 5 binaries, found $binary_count" >&2; exit 1; }

"$build_dir/vst2_host_contract" "$vst2/Contents/MacOS/CamelCrusher"
"$build_dir/vst2_editor_smoke" "$vst2/Contents/MacOS/CamelCrusher"
"$build_dir/modern_vst3_bundle_smoke" "$vst3"
"$build_dir/modern_vst3_editor_smoke" "$vst3"
"$build_dir/au_stereo_contract"

# The AU extension is an executable, not a dlopen-able module. Check that the
# staged AU code and its runtime bridge are exactly the binaries just tested.
extension="Contents/PlugIns/CamelCrusherAUUI.appex/Contents"
cmp "$au/$extension/MacOS/CamelCrusherAU" \
    "$build_dir/CamelCrusherHost.app/$extension/MacOS/CamelCrusherAU"
cmp "$au/$extension/Frameworks/libcamelcrusher_runtime_bridge.dylib" \
    "$build_dir/CamelCrusherHost.app/$extension/Frameworks/libcamelcrusher_runtime_bridge.dylib"
echo "Packaged VST2/VST3 processing and editors, AU routing, signatures and AU payload checks passed."
