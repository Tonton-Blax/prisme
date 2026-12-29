#!/bin/sh
# Run from the project root. Default: host and Web. "strict" adds pi32v2 and fm1-live.
set -eu
mkdir -p .upstream
checkout() {
    dest=".upstream/${1#*/}"
    if [ ! -e "$dest" ]; then
        git init -q "$dest"
        git -C "$dest" remote add upstream "https://github.com/$1.git"
        git -C "$dest" fetch --depth 1 upstream "$2"
        git -C "$dest" switch -c fmsynth FETCH_HEAD
    fi
    test "$(git -C "$dest" rev-parse HEAD)" = "$2" || { echo "Unexpected revision in $dest"; exit 1; }
}
checkout tidelands/fm1-base 7bc43d485ee4bc3e2735f05beab88d5e897e4940
base=.upstream/fm1-base
git -C "$base" submodule update --init --depth 1
if ! git -C "$base" apply --reverse --check ../../tools/fm1-base.patch 2>/dev/null; then
    git -C "$base" apply ../../tools/fm1-base.patch
fi
test -x .venv/bin/python || python3 -m venv .venv
.venv/bin/python -m pip install --disable-pip-version-check pillow==13.0.0
sh "$base/tools/setup_toolchain.sh" --only zig,fm1-reader
if [ "${1:-}" = strict ]; then
    checkout joakimeriksson/fm1-emu 80943d68cb508865701e057a755be468e51d8837
    (cd .upstream/fm1-emu && cargo build --locked --release -p fm1-live)
    sh "$base/tools/setup_toolchain.sh" --only ac79-sdk
    if [ ! -x .upstream/llvm/bin/clang ]; then
        case "$(uname -s)-$(uname -m)" in
            Darwin-arm64) arch=macos-arm64; digest=98327d3dccc3ea12021ed2473a91f70b46c75734f3c1b91ce51356a7e9565f22 ;;
            Linux-x86_64) arch=linux-x64; digest=18573c12d80b9c94d69b5a977e6a1f971d8c79729eec958a7bf882fe6d35a983 ;;
            *) echo "Install pi32v2-llvm 23.1.8-6 in .upstream/llvm"; exit 1 ;;
        esac
        curl -fL "https://github.com/tidelands/pi32v2-llvm/releases/download/pi32v2-23.1.8-6/pi32v2-llvm-23.1.8-6-$arch.tar.xz" -o .upstream/llvm.tar.xz
        echo "$digest  .upstream/llvm.tar.xz" | shasum -a 256 -c -
        mkdir -p .upstream/llvm
        tar -xf .upstream/llvm.tar.xz -C .upstream/llvm --strip-components=1
    fi
fi
