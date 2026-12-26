#!/usr/bin/env bash
# Builds ProsperoPresence on your own PC, so you can test without waiting for GitHub.
# Everything ends up in the dist/ folder.
#
#   ./build.sh              the app, the command-line version and the payload
#   ./build.sh linux        the app and the command-line version for Linux
#   ./build.sh windows      the app and the command-line version for Windows (.exe)
#   ./build.sh payload      prosperopresence.elf, the payload for the PS5
#   ./build.sh python       the old Python app and command-line version for Linux
#   (several at once also work: ./build.sh linux payload)
#
# One-time setup on CachyOS / Arch:
#   sudo pacman -S --needed rustup mingw-w64-gcc clang lld llvm make unzip curl
#   rustup default stable
#   rustup target add x86_64-pc-windows-gnu
# For "python" also: sudo pacman -S --needed uv
set -euo pipefail
cd "$(dirname "$0")"

targets=("$@")
[ ${#targets[@]} -eq 0 ] && targets=(linux windows payload)
want() { [[ " ${targets[*]} " == *" $1 "* ]]; }

need() {
    if ! command -v "$1" >/dev/null 2>&1; then
        echo "Missing: $1. Install it with: $2" >&2
        exit 1
    fi
}

mkdir -p dist
built=()

if want linux; then
    need cargo "sudo pacman -S rustup && rustup default stable"
    echo "==> The app and the command-line version for Linux"
    cargo build --release --manifest-path rust/Cargo.toml --features app --bins
    cp rust/target/release/presence5-app dist/prosperopresence-linux
    cp rust/target/release/presence5-cli dist/prosperopresence-linux-cli
    built+=(dist/prosperopresence-linux dist/prosperopresence-linux-cli)
fi

if want windows; then
    need cargo "sudo pacman -S rustup && rustup default stable"
    need x86_64-w64-mingw32-gcc "sudo pacman -S mingw-w64-gcc"
    echo "==> The app and the command-line version for Windows"
    if [ "${PRESENCE5_BUILD_STD:-}" = "1" ]; then
        # For machines where the Windows target can't be downloaded: build the
        # standard library from source (needs Rust's library source in place).
        RUSTC_BOOTSTRAP=1 cargo build --release --manifest-path rust/Cargo.toml --features app --bins \
            -Zbuild-std=std,panic_abort --target x86_64-pc-windows-gnu
    else
        if ! rustup target list --installed | grep -qx x86_64-pc-windows-gnu; then
            rustup target add x86_64-pc-windows-gnu
        fi
        cargo build --release --manifest-path rust/Cargo.toml --features app --bins --target x86_64-pc-windows-gnu
    fi
    cp rust/target/x86_64-pc-windows-gnu/release/presence5-app.exe dist/prosperopresence-windows.exe
    cp rust/target/x86_64-pc-windows-gnu/release/presence5-cli.exe dist/prosperopresence-cli.exe
    built+=(dist/prosperopresence-windows.exe dist/prosperopresence-cli.exe)
fi

if want payload; then
    need make "sudo pacman -S make"
    need clang "sudo pacman -S clang lld llvm"
    # The commit that added firmware 14.42; the latest SDK release stops at 14.22.
    sdk_commit=dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0
    sdk="${PS5_PAYLOAD_SDK:-$HOME/.cache/presence5/ps5-payload-sdk-${sdk_commit:0:7}}"
    if [ ! -d "$sdk" ]; then
        need git "sudo pacman -S git"
        echo "==> Building the PS5 payload SDK (once) in $sdk"
        src="$(mktemp -d)"
        git init -q "$src"
        git -C "$src" fetch -q --depth 1 https://github.com/ps5-payload-dev/sdk.git "$sdk_commit"
        git -C "$src" checkout -q FETCH_HEAD
        make -C "$src" DESTDIR="$sdk" install
        rm -rf "$src"
    fi
    echo "==> prosperopresence.elf"
    make -B -C payload PS5_PAYLOAD_SDK="$sdk"
    cp payload/prosperopresence.elf dist/prosperopresence.elf
    built+=(dist/prosperopresence.elf)
fi

if want python; then
    need uv "sudo pacman -S uv"
    echo "==> The old Python app and command-line version for Linux"
    uv sync
    uv run pyinstaller --noconfirm --onefile --windowed --name presence5-python-linux \
        --distpath dist --workpath build/pyinstaller --specpath build --paths client client/gui.py
    uv run pyinstaller --noconfirm --onefile --name presence5-python-linux-cli \
        --distpath dist --workpath build/pyinstaller --specpath build --paths client client/main.py
    built+=(dist/presence5-python-linux dist/presence5-python-linux-cli)
fi

echo
echo "Done. In dist/:"
for f in "${built[@]}"; do
    printf "  %-32s %s\n" "$(basename "$f")" "$(du -h "$f" | cut -f1)"
done
