#!/usr/bin/env bash

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd "$script_dir/.." && pwd)"
workspace_dir="$(cd "$repo_dir/.." && pwd)"

work_dir="${MEDIASFU_UNITY_DESKTOP_WORK_DIR:-$HOME/mediasfu-unity-desktop-build}"
depot_tools_dir=""
webrtc_checkout_dir=""
webrtc_source_dir=""
webrtc_branch="branch-heads/6151"
webrtc_out_name="out/mediasfu_linux_x64_release"
libmediasoupclient_source=""
artifact_dir=""
jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"
skip_fetch=false
skip_webrtc_build=false
skip_mediasoup_build=false
use_clang=false

usage() {
    cat <<'EOF'
Usage: build_unity_desktop_webrtc.sh [options]

Builds the real Linux x86_64 desktop dependency lane for the Unity plugin:
full native libwebrtc, libmediasoupclient, and libsdptransform.

Options:
  --work-dir PATH                   Build workspace. Default: ~/mediasfu-unity-desktop-build
  --depot-tools-dir PATH            depot_tools path. Default: WORK_DIR/depot_tools
  --webrtc-checkout-dir PATH        WebRTC checkout parent. Default: WORK_DIR/webrtc-desktop
  --webrtc-source-dir PATH          Existing WebRTC src export. Must be named src.
  --webrtc-branch REF               WebRTC branch/ref. Default: branch-heads/6151
  --webrtc-out-name PATH            WebRTC output under src. Default: out/mediasfu_linux_x64_release
  --libmediasoupclient-source PATH  libmediasoupclient source directory.
  --artifact-dir PATH               Staging directory. Default: ../tmp/unity-native-desktop/linux-x86_64
  --jobs N                          Parallel jobs. Default: CPU count
  --clang                           Build WebRTC with clang instead of system GCC.
  --skip-fetch                      Use an existing WebRTC checkout.
  --skip-webrtc-build               Reuse an existing libwebrtc build output.
  --skip-mediasoup-build            Only stage/verify libwebrtc.
  --help                            Show this help text.

Notes:
  The default branch matches the current MediaSFU Android/Kotlin WebRTC M137 lane.
  If the whole stack moves to libmediasoupclient's latest documented lane, pass the
  matching branch, for example --webrtc-branch branch-heads/7339.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --work-dir)
            shift
            work_dir="${1:?--work-dir requires a value}"
            ;;
        --depot-tools-dir)
            shift
            depot_tools_dir="${1:?--depot-tools-dir requires a value}"
            ;;
        --webrtc-checkout-dir)
            shift
            webrtc_checkout_dir="${1:?--webrtc-checkout-dir requires a value}"
            ;;
        --webrtc-source-dir)
            shift
            webrtc_source_dir="${1:?--webrtc-source-dir requires a value}"
            ;;
        --webrtc-branch)
            shift
            webrtc_branch="${1:?--webrtc-branch requires a value}"
            ;;
        --webrtc-out-name)
            shift
            webrtc_out_name="${1:?--webrtc-out-name requires a value}"
            ;;
        --libmediasoupclient-source)
            shift
            libmediasoupclient_source="${1:?--libmediasoupclient-source requires a value}"
            ;;
        --artifact-dir)
            shift
            artifact_dir="${1:?--artifact-dir requires a value}"
            ;;
        --jobs)
            shift
            jobs="${1:?--jobs requires a value}"
            ;;
        --clang)
            use_clang=true
            ;;
        --skip-fetch)
            skip_fetch=true
            ;;
        --skip-webrtc-build)
            skip_webrtc_build=true
            ;;
        --skip-mediasoup-build)
            skip_mediasoup_build=true
            ;;
        --help)
            usage
            exit 0
            ;;
        *)
            echo "error: unknown option '$1'" >&2
            usage >&2
            exit 1
            ;;
    esac
    shift
done

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "error: this script builds the Linux x86_64 desktop dependency lane. Use build_unity_desktop_webrtc.ps1 on Windows." >&2
    exit 1
fi

if [[ -z "$depot_tools_dir" ]]; then
    depot_tools_dir="$work_dir/depot_tools"
fi
if [[ -z "$webrtc_checkout_dir" ]]; then
    webrtc_checkout_dir="$work_dir/webrtc-desktop"
fi
use_existing_webrtc_source=false
if [[ -n "$webrtc_source_dir" ]]; then
    use_existing_webrtc_source=true
    webrtc_source_dir="$(cd "$(dirname "$webrtc_source_dir")" && pwd)/$(basename "$webrtc_source_dir")"
    webrtc_checkout_dir="$(cd "$(dirname "$webrtc_source_dir")" && pwd)"
fi
if [[ -z "$libmediasoupclient_source" ]]; then
    libmediasoupclient_source="$workspace_dir/mediasfu-mediasoup-client-android/mediasoup-client/deps/libmediasoupclient"
fi
if [[ -z "$artifact_dir" ]]; then
    artifact_dir="$workspace_dir/tmp/unity-native-desktop/linux-x86_64"
fi

if [[ -z "$webrtc_source_dir" ]]; then
    webrtc_source_dir="$webrtc_checkout_dir/src"
fi
webrtc_out_dir="$webrtc_source_dir/$webrtc_out_name"
mediasoup_build_dir="$work_dir/build/libmediasoupclient-linux-x86_64"

step() {
    printf '\n==> %s\n' "$1"
}

require_command() {
    if ! command -v "$1" >/dev/null 2>&1; then
        echo "error: required command '$1' was not found on PATH" >&2
        exit 1
    fi
}

first_existing_path() {
    local candidate
    for candidate in "$@"; do
        if [[ -e "$candidate" ]]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

ensure_gclient_config_for_existing_webrtc_source() {
    local checkout_dir="$1"
    local source_dir="$2"
    local source_leaf
    source_leaf="$(basename "$source_dir")"
    if [[ "$source_leaf" != "src" ]]; then
        echo "error: existing WebRTC source must be named 'src' so its DEPS paths resolve correctly: $source_dir" >&2
        exit 1
    fi

    local gclient_file="$checkout_dir/.gclient"
    if [[ -f "$gclient_file" ]]; then
        return 0
    fi

    cat > "$gclient_file" <<'EOF'
solutions = [
  {
    "name": "src",
    "url": None,
    "deps_file": "DEPS",
    "managed": False,
    "custom_deps": {},
    "custom_vars": {},
  },
]
target_os = ['linux']
EOF
    echo "created unmanaged gclient config for existing WebRTC source: $gclient_file"
}

require_command git
require_command cmake

mkdir -p "$work_dir" "$artifact_dir"

step "Configuration"
cat <<EOF
workDir=$work_dir
depotToolsDir=$depot_tools_dir
webrtcCheckoutDir=$webrtc_checkout_dir
webrtcSourceDir=$webrtc_source_dir
webrtcBranch=$webrtc_branch
webrtcOutDir=$webrtc_out_dir
libmediasoupclientSource=$libmediasoupclient_source
artifactDir=$artifact_dir
jobs=$jobs
useClang=$use_clang
EOF

if [[ ! -d "$libmediasoupclient_source" ]]; then
    echo "error: libmediasoupclient source directory not found: $libmediasoupclient_source" >&2
    exit 1
fi

if [[ "$skip_fetch" != true ]]; then
    step "Preparing depot_tools"
    if [[ ! -d "$depot_tools_dir" ]]; then
        git clone https://chromium.googlesource.com/chromium/tools/depot_tools.git "$depot_tools_dir"
    fi
    export PATH="$depot_tools_dir:$PATH"

    step "Fetching WebRTC source"
    mkdir -p "$webrtc_checkout_dir"
    if [[ "$use_existing_webrtc_source" != true && ! -d "$webrtc_source_dir" ]]; then
        (cd "$webrtc_checkout_dir" && fetch --nohooks webrtc)
    fi
    if [[ "$use_existing_webrtc_source" != true ]]; then
        (cd "$webrtc_source_dir" && git fetch origin)
        (cd "$webrtc_source_dir" && git checkout "$webrtc_branch")
    else
        ensure_gclient_config_for_existing_webrtc_source "$webrtc_checkout_dir" "$webrtc_source_dir"
    fi
    (cd "$webrtc_checkout_dir" && gclient sync --with_branch_heads --jobs "$jobs")
    (cd "$webrtc_checkout_dir" && gclient runhooks)
else
    export PATH="$depot_tools_dir:$PATH"
fi

if [[ ! -d "$webrtc_source_dir" ]]; then
    echo "error: WebRTC source directory not found: $webrtc_source_dir" >&2
    exit 1
fi

if [[ "$use_clang" == true ]]; then
    is_clang_arg="is_clang=true"
else
    is_clang_arg="is_clang=false"
fi

gn_args="is_debug=false \
is_component_build=false \
$is_clang_arg \
target_os=\"linux\" \
target_cpu=\"x64\" \
rtc_include_tests=false \
rtc_build_examples=false \
rtc_build_tools=false \
proprietary_codecs=true \
ffmpeg_branding=\"Chrome\" \
rtc_use_h264=true \
rtc_include_ilbc=true \
rtc_include_builtin_audio_codecs=true \
rtc_include_builtin_video_codecs=true \
rtc_enable_sctp=true \
rtc_enable_symbol_export=true \
use_rtti=true \
use_custom_libcxx=false \
treat_warnings_as_errors=false \
use_ozone=true"

if [[ "$skip_webrtc_build" != true ]]; then
    step "Building full desktop libwebrtc for Linux x86_64"
    (cd "$webrtc_source_dir" && gn gen "$webrtc_out_dir" --args="$gn_args")
    (cd "$webrtc_source_dir" && ninja -C "$webrtc_out_dir" -j "$jobs" webrtc)
fi

webrtc_lib="$(first_existing_path "$webrtc_out_dir/obj/libwebrtc.a")" || {
    echo "error: expected a full desktop WebRTC static library at $webrtc_out_dir/obj/libwebrtc.a" >&2
    exit 1
}

staged_webrtc_lib="$artifact_dir/libwebrtc.a"
cp "$webrtc_lib" "$staged_webrtc_lib"
echo "staged libwebrtc=$staged_webrtc_lib"

if [[ "$skip_mediasoup_build" != true ]]; then
    step "Building libmediasoupclient against the same WebRTC output"
    mkdir -p "$mediasoup_build_dir"
    cmake -S "$libmediasoupclient_source" -B "$mediasoup_build_dir" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DMEDIASOUPCLIENT_BUILD_TESTS=OFF \
        -DLIBWEBRTC_INCLUDE_PATH:PATH="$webrtc_source_dir" \
        -DLIBWEBRTC_LIBRARY_PATH:FILEPATH="$staged_webrtc_lib" \
        -DLIBWEBRTC_BINARY_PATH:PATH="$artifact_dir" \
        -DCMAKE_CXX_FLAGS="-fvisibility=hidden"
    cmake --build "$mediasoup_build_dir" --config Release

    mediasoup_lib="$(first_existing_path "$mediasoup_build_dir/libmediasoupclient.a" "$mediasoup_build_dir/mediasoupclient.a")" || {
        echo "error: libmediasoupclient.a was not produced under $mediasoup_build_dir" >&2
        exit 1
    }
    sdptransform_lib="$(first_existing_path "$mediasoup_build_dir/libsdptransform/libsdptransform.a" "$mediasoup_build_dir/deps/libsdptransform/libsdptransform.a")" || {
        echo "error: libsdptransform.a was not produced under $mediasoup_build_dir" >&2
        exit 1
    }

    cp "$mediasoup_lib" "$artifact_dir/libmediasoupclient.a"
    cp "$sdptransform_lib" "$artifact_dir/libsdptransform.a"
fi

metadata_path="$artifact_dir/BUILD_METADATA.md"
cat > "$metadata_path" <<EOF
# MediaSFU Unity Desktop WebRTC Dependencies

Platform: Linux x86_64
WebRTC branch: $webrtc_branch
WebRTC out dir: $webrtc_out_dir
GN args:

\`\`\`
$gn_args
\`\`\`

Staged artifacts:

- libwebrtc.a
- libmediasoupclient.a
- libsdptransform.a

Codec notes:

- VP8, VP9, Opus, PCMU, and PCMA are included through WebRTC builtin codec factories.
- H264 requires proprietary_codecs=true, ffmpeg_branding="Chrome", and rtc_use_h264=true.
EOF

step "Complete"
echo "Artifacts staged in $artifact_dir"
