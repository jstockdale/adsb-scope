#!/bin/sh
# check_vendored.sh - is each vendored third-party component exactly its
# upstream release plus the patch in patches/ (VENDOR.md, PATCHES.md)?
#
#   components/esp_hosted      = espressif/esp_hosted 2.12.3 from the component
#                                registry (host part) + patches/esp_hosted_adsb_scope.patch
#   components/cpp_bus_driver  = github.com/Llgok/cpp_bus_driver at 158b9c3
#                                + patches/cpp_bus_driver_adsb_scope.patch
#
# Fails if a vendored tree was edited without its patch being updated (as the
# 2026-09 DMA fence was, in untracked managed_components/, and then lost), or
# if a patch no longer describes the tree. Needs curl, unzip, git, sha256sum
# and the network. Run from anywhere: sh .github/scripts/check_vendored.sh
set -eu

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
fail=0

# ---- esp_hosted: registry 2.12.3 ----
EH_URL=https://components-file.espressif.com/components/espressif/esp_hosted/2.12.3/espressif__esp_hosted-v2.12.3.zip
EH_SHA256=db3c7a7b5fd807d1fd452d888f0a25b6caed6c0b8450eff61b729075127e26e1
curl -sSfL -o "$WORK/eh.zip" "$EH_URL"
echo "$EH_SHA256  $WORK/eh.zip" | sha256sum -c --quiet -
mkdir -p "$WORK/eh/zip" "$WORK/eh/repo/components/esp_hosted"
unzip -q "$WORK/eh.zip" -d "$WORK/eh/zip"
# the host part only, as VENDOR.md lists it
for f in CMakeLists.txt Kconfig idf_component.yml LICENSE README.md CHANGELOG.md sdkconfig.rename host common; do
    cp -a "$WORK/eh/zip/$f" "$WORK/eh/repo/components/esp_hosted/"
done
(cd "$WORK/eh/repo" && git apply "$ROOT/patches/esp_hosted_adsb_scope.patch")
if diff -r --exclude=.git "$WORK/eh/repo/components/esp_hosted" "$ROOT/components/esp_hosted"; then
    echo "esp_hosted: registry 2.12.3 + patches/esp_hosted_adsb_scope.patch = components/esp_hosted"
else
    echo "FAIL: components/esp_hosted is not registry 2.12.3 + patches/esp_hosted_adsb_scope.patch (differences above)"
    fail=1
fi

# ---- cpp_bus_driver: upstream at the pinned commit ----
CBD_URL=https://github.com/Llgok/cpp_bus_driver
CBD_REV=158b9c3f4a6ef5fb1e67adf0f307758593bf9649
git init -q "$WORK/cbd"
git -C "$WORK/cbd" fetch -q --depth 1 "$CBD_URL" "$CBD_REV"
git -C "$WORK/cbd" checkout -q FETCH_HEAD
(cd "$WORK/cbd" && git apply "$ROOT/patches/cpp_bus_driver_adsb_scope.patch")
if diff -r --exclude=.git "$WORK/cbd" "$ROOT/components/cpp_bus_driver"; then
    echo "cpp_bus_driver: upstream ${CBD_REV%${CBD_REV#???????}} + patches/cpp_bus_driver_adsb_scope.patch = components/cpp_bus_driver"
else
    echo "FAIL: components/cpp_bus_driver is not upstream $CBD_REV + patches/cpp_bus_driver_adsb_scope.patch (differences above)"
    fail=1
fi

exit $fail
