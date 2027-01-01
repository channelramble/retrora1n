#!/bin/bash
set -u
# In a Terminal opened with Rosetta, Apple's tools would run as Intel programs, and the newest ones can't.
if [ "$(/usr/sbin/sysctl -n sysctl.proc_translated 2>/dev/null)" = 1 ]; then
    exec /usr/bin/arch -arm64 /bin/bash "$0" "$@"
fi
cd "$(dirname "$0")" || exit 1
export PATH="/opt/homebrew/bin:/usr/local/bin:/opt/local/bin:$PATH"

DEFAULT_OUT="out/D10-unsigned.ipsw"
last=0

if ! xcode-select -p >/dev/null 2>&1; then
    echo "macOS asks in a window of its own whether to install Apple's command line"
    echo "tools. Click Install there. This goes on by itself when they are installed."
    echo "If you closed that window, close this one too and start again."
    xcode-select --install >/dev/null 2>&1 || true
    until xcode-select -p >/dev/null 2>&1; do
        sleep 5
    done
fi

if ! command -v python3 >/dev/null 2>&1 || ! python3 -c 'import sys; raise SystemExit(sys.version_info < (3, 10))' >/dev/null 2>&1; then
    echo "ERROR: This needs Python 3.10 or newer. Install it from" >&2
    echo "https://www.python.org/downloads/ and then start this again." >&2
    exit 1
fi

pause() {
    if [ -t 0 ]; then
        read -r -p "Press Enter to continue..." _ || true
    fi
}

# new: also offers the usual name, so that a build under another one can stay.
select_archive() {
    local path pick index note
    local -a files
    files=()
    OUT="$DEFAULT_OUT"
    for path in out/*.[iI][pP][sS][wW]; do
        [ -f "$path" ] || continue
        files+=("$path")
    done
    if [ "${1:-}" = new ] && [ ! -e "$DEFAULT_OUT" ]; then
        files+=("$DEFAULT_OUT")
    fi
    if [ "${#files[@]}" -eq 0 ] || { [ "${#files[@]}" -eq 1 ] && [ "${files[0]}" = "$DEFAULT_OUT" ]; }; then
        return 0
    fi
    echo "Select the archive for this action"
    index=1
    for path in "${files[@]}"; do
        note=""
        [ -e "$path" ] || note=" (build a new one)"
        printf '  %d) %q%s\n' "$index" "$path" "$note"
        index=$((index + 1))
    done
    read -r -p "Archive number (Enter cancels): " pick || return 1
    index=1
    for path in "${files[@]}"; do
        if [ "$pick" = "$index" ]; then
            OUT="$path"
            return 0
        fi
        index=$((index + 1))
    done
    echo "nothing selected"
    return 1
}

ask_options() {
    local answer extras
    OPTIONS=""
    extras=$(python3 -B tools/extras.py) || return 1
    OPTIONS="--extras $extras"
    echo
    echo "Cellular is experimental and needs the files this phone had on iOS 15 (option 4)."
    read -r -p "Include it? It stays off until you turn it on. [y/N]: " answer || return 1
    case "$answer" in
      [yY]*) OPTIONS="$OPTIONS --cellular" ;;
    esac
}

# Asks what should be in it and builds $OUT. Arguments go to build.py.
build_ipsw() {
    ask_options || return 1
    echo "Building IPSW (first run downloads firmware and tools)..."
    python3 -B build.py build --out "$OUT" $OPTIONS "$@"
    last=$?
}

verify_ipsw() {
    python3 -B build.py check "$OUT"
    last=$?
    if [ "$last" -eq 0 ]; then
        echo "OK: $PWD/$OUT"
    else
        echo "Verify failed." >&2
    fi
}

# messages.command only wants this step, not the menu.
if [ "${1:-}" = messages ]; then
    python3 -B build.py messages
    last=$?
    pause
    exit "$last"
fi

while true; do
    echo
    echo "retrost0rm installer"
    echo "Default build output: $DEFAULT_OUT"
    echo "For the first time, take 4, 1, 2, 3 in this order. h explains every step."
    echo "  1) Build and verify the IPSW"
    echo "  2) Install"
    echo "  3) Just Boot"
    echo "  4) Save this phone's files (on stock iOS 15, before installing)"
    echo "  5) Cellular on or off (after the setup of iOS 6)"
    echo "  6) Copy this Mac's messages to the iPhone (optional, after the setup)"
    echo "  7) Quit"
    echo "  h) Help"
    if ! read -r -p "Type a number or h and press Return (Return alone quits): " choice; then
        echo
        exit "$last"
    fi
    case "${choice:-7}" in
      1)
        select_archive new || continue
        if [ -e "$OUT" ] || [ -L "$OUT" ]; then
            echo "IPSW exists, verifying..."
            verify_ipsw
            echo
            read -r -p "Build it again, for example with other extras? [y/N]: " again || continue
            case "$again" in
              [yY]*) ;;
              *) continue ;;
            esac
            echo "The old file stays until the new one is finished."
        fi
        build_ipsw --replace || continue
        if [ "$last" -eq 0 ]; then
            verify_ipsw
        else
            echo "Build failed." >&2
        fi
        pause
        ;;
      2)
        select_archive || continue
        if [ "$OUT" = "$DEFAULT_OUT" ] && [ ! -e "$OUT" ] && [ ! -L "$OUT" ]; then
            echo "No IPSW yet, building first..."
            build_ipsw || continue
            if [ "$last" -ne 0 ]; then
                echo "Build failed." >&2
                pause
                continue
            fi
        fi
        python3 -B build.py install "$OUT"
        last=$?
        if [ "$last" -eq 0 ]; then
            echo "Install done. Pick 3 to boot."
        else
            echo "Install failed." >&2
        fi
        pause
        ;;
      3)
        python3 -B build.py boot
        last=$?
        if [ "$last" -eq 0 ]; then
            echo "Booted (iPhone USB detected)."
        else
            echo "Boot failed." >&2
        fi
        pause
        ;;
      4)
        python3 -B build.py save
        last=$?
        if [ "$last" -ne 0 ]; then
            echo "Save failed. h explains this step." >&2
        fi
        pause
        ;;
      5)
        python3 -B build.py cellular
        last=$?
        if [ "$last" -ne 0 ]; then
            echo "Something went wrong. h explains this step." >&2
        fi
        pause
        ;;
      6)
        python3 -B build.py messages
        last=$?
        if [ "$last" -ne 0 ]; then
            echo "Something went wrong. h explains this step." >&2
        fi
        pause
        ;;
      h|H|help)
        echo
        python3 -B build.py help
        pause
        ;;
      7|q|Q)
        exit "$last"
        ;;
      *)
        echo "Enter 1-7 or h."
        ;;
    esac
done
