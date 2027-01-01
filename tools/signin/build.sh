#!/bin/bash
# Tests what can be tested on a Mac, then builds the sign-in in the current folder: iOS 6's part (SkeuseSignIn.dylib), what keeps
# iMessage and FaceTime signed in (SkeuseStaySignedIn.dylib), iOS 10's part (skeuse_signin10), and what Apple's two services need
# here (libSkeuSEAkdShim.dylib, libSkeuSEAdidShim.dylib).
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
od=$src/../ondevice

xcrun clang -fobjc-arc -Wall -Wextra -Werror "$src/test_pages.m" -framework Foundation -o test_pages
./test_pages
# -w because the additions are made for 32 bits
for test in test_dialogs test_requests test_stay; do
    xcrun clang -fblocks -w "$src/$test.m" -framework Foundation -o $test
    ./$test
done

for name in SkeuseSignIn SkeuseStaySignedIn; do
    xcrun clang -target armv7s-apple-ios6.0 -marm -O2 -fblocks -fno-stack-protector -D_FORTIFY_SOURCE=0 -Wall -Wextra -Werror \
        -Wno-unused-parameter -Wno-incompatible-sysroot -c "$src/$name.m" -o "$name.o"
    # The programs that it loads into have what this uses. If anything is missing anyway, it doesn't load at all.
    xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -dylib -undefined dynamic_lookup -bind_at_load -w \
        -install_name "/Library/MobileSubstrate/DynamicLibraries/$name.dylib" -o "$name.dylib" "$name.o" "$od/tbd/libSystem.tbd"
    codesign -f -s - "$name.dylib"
done

cc=(xcrun clang -target arm64-apple-ios10.0 -O1 -fblocks -fno-stack-protector -Wall -Wextra -Werror
    -Wno-unused-parameter -Wno-incompatible-sysroot)
ld=(xcrun ld -arch arm64 -platform_version ios 10.0 10.0 -bind_at_load)
plain=-fno-objc-msgsend-selector-stubs  # iOS 10 doesn't know these. Compilers that are too old to make them don't know the option
xcrun clang $plain -E -x c /dev/null > /dev/null 2>&1 || plain=
"${cc[@]}" -fobjc-arc $plain -c "$src/skeuse_signin10.m" -o skeuse_signin10.o
"${ld[@]}" -e _main -sectcreate __TEXT __info_plist "$src/Info.plist" -o skeuse_signin10 skeuse_signin10.o \
    "$src"/tbd/*.tbd "$od/tbd64/libSystem.tbd"
python3 -B "$od/macho64_relink.py" skeuse_signin10
for shim in AkdShim AdidShim; do
    lib=libSkeuSE$shim.dylib
    "${cc[@]}" -D_FORTIFY_SOURCE=0 -c "$src/$shim.c" -o "$shim.o"
    # iOS 10's dyld wants a version, and Apple's services ask for 1.
    "${ld[@]}" -dylib -not_for_dyld_shared_cache -no_warn_inits -install_name "/usr/lib/$lib" -compatibility_version 1 \
        -current_version 1 -o "$lib" "$shim.o" "$src"/tbd/{CoreFoundation,libobjc}.tbd "$od/tbd64/libSystem.tbd"
    codesign -f -s - "$lib"
done
codesign -f -s - --entitlements "$src/skeuse_signin10.ent.plist" skeuse_signin10
codesign --verify SkeuseSignIn.dylib SkeuseStaySignedIn.dylib skeuse_signin10 libSkeuSE{Akd,Adid}Shim.dylib
