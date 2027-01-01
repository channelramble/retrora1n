#!/bin/bash
# Tests everything that can be tested on a Mac, and builds SkeuseLockScreen.dylib in the current folder.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
name=SkeuseLockScreen
xcrun clang -target armv7s-apple-ios6.0 -marm -O2 -ffreestanding -Wall -Wextra -Werror \
    -Wno-unused-parameter -Wno-incompatible-sysroot -c "$src/$name.m" -o "$name.o"
# SpringBoard has loaded what this uses. If anything is missing anyway, the library doesn't load at all. It's the first addition to
# start, so CoreFoundation is named: then that's ready.
xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -dylib -undefined dynamic_lookup -bind_at_load -w \
    -install_name "/Library/MobileSubstrate/DynamicLibraries/$name.dylib" -o "$name.dylib" "$name.o" "$src"/../ondevice/tbd/{CoreFoundation,libSystem}.tbd
codesign -f -s - "$name.dylib"
codesign --verify "$name.dylib"

# -w because the stand-ins for iOS 6 only have what the test needs
xcrun clang -fno-objc-arc -w "$src/test_lock.m" -framework Foundation -o test_lock
./test_lock
