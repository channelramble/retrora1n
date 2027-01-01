#!/bin/bash
# Tests what can be tested on a Mac, then builds what iOS 10's heat service needs in iOS 6, in the current folder: the library
# that takes the place of its own ones (libSkeuHeat.dylib) and the program that runs it (skeuse_heatd).
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)

# -w because some of the functions have the names of macOS's own
xcrun clang -fblocks -D_FORTIFY_SOURCE=0 -w "$src/test_heat.m" -framework CoreFoundation -lobjc -o test_heat
./test_heat

cc=(xcrun clang -target armv7s-apple-ios6.0 -marm -O2 -fblocks -fno-stack-protector -D_FORTIFY_SOURCE=0 -Wall -Wextra -Werror
    -Wno-unused-parameter -Wno-incompatible-sysroot)
"${cc[@]}" -c "$src/skeuse_heat.m" -o skeuse_heat.o
"${cc[@]}" -c "$src/skeuse_heatd.c" -o skeuse_heatd.o
ld=(xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -bind_at_load -w)
passed_on=("$src/../ondevice/tbd/libSystem.tbd" "$src"/tbd/*.tbd)
# The service looks for everything here, so this library passes on iOS 6's. The version is as high as any that it asks for.
reexported=(); for stub in "${passed_on[@]}"; do reexported+=(-reexport_library "$stub"); done
"${ld[@]}" -dylib -compatibility_version 9999 -current_version 9999 -install_name /usr/lib/libSkeuHeat.dylib -o libSkeuHeat.dylib \
    skeuse_heat.o "${reexported[@]}"
"${ld[@]}" -e _main -o skeuse_heatd skeuse_heatd.o libSkeuHeat.dylib "${passed_on[@]}"
codesign -f -s - libSkeuHeat.dylib
codesign -f -s - --entitlements "$src/skeuse_heatd.ent.plist" skeuse_heatd
codesign --verify libSkeuHeat.dylib skeuse_heatd
