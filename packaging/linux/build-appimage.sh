#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF' >&2
Usage: build-appimage.sh \
  --build-dir <dir> \
  --qt-root <dir> \
  --build-number <id> \
  --output-dir <dir> \
  [--repo-dir <dir>] \
  [--tools-dir <dir>] \
  [--max-glibc <ver>] \
  [--max-glibcxx <ver>] \
  [--max-cxxabi <ver>]
EOF
  exit 1
}

BUILD_DIR=""
QT_ROOT=""
BUILD_NUMBER=""
OUTPUT_DIR=""
REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TOOLS_DIR=""
MAX_GLIBC="2.28"
MAX_GLIBCXX="3.4.25"
MAX_CXXABI="1.3.11"

LINUXDEPLOY_VERSION="1-alpha-20250213-2"
LINUXDEPLOY_URL="https://github.com/linuxdeploy/linuxdeploy/releases/download/${LINUXDEPLOY_VERSION}/linuxdeploy-x86_64.AppImage"
LINUXDEPLOY_SHA256="4648f278ab3ef31f819e67c30d50f462640e5365a77637d7e6f2ad9fd0b4522a"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) BUILD_DIR="${2:-}"; shift 2 ;;
    --qt-root) QT_ROOT="${2:-}"; shift 2 ;;
    --build-number) BUILD_NUMBER="${2:-}"; shift 2 ;;
    --output-dir) OUTPUT_DIR="${2:-}"; shift 2 ;;
    --repo-dir) REPO_DIR="${2:-}"; shift 2 ;;
    --tools-dir) TOOLS_DIR="${2:-}"; shift 2 ;;
    --max-glibc) MAX_GLIBC="${2:-}"; shift 2 ;;
    --max-glibcxx) MAX_GLIBCXX="${2:-}"; shift 2 ;;
    --max-cxxabi) MAX_CXXABI="${2:-}"; shift 2 ;;
    -h|--help) usage ;;
    *) echo "Unknown option: $1" >&2; usage ;;
  esac
done

[[ -n "$BUILD_DIR" && -n "$QT_ROOT" && -n "$BUILD_NUMBER" && -n "$OUTPUT_DIR" ]] || usage
[[ "$BUILD_NUMBER" =~ ^[A-Za-z0-9._-]+$ ]] || {
  echo "Invalid build number: $BUILD_NUMBER" >&2
  exit 1
}

BUILD_DIR="$(realpath "$BUILD_DIR")"
QT_ROOT="$(realpath "$QT_ROOT")"
REPO_DIR="$(realpath "$REPO_DIR")"
mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR="$(realpath "$OUTPUT_DIR")"

if [[ -z "$TOOLS_DIR" ]]; then
  TOOLS_DIR="${OUTPUT_DIR}/_tools"
fi
mkdir -p "$TOOLS_DIR"
TOOLS_DIR="$(realpath "$TOOLS_DIR")"

PYTHON_BIN="${PYTHON_BIN:-python3}"
if ! command -v "$PYTHON_BIN" >/dev/null 2>&1; then
  echo "Python interpreter not found: $PYTHON_BIN" >&2
  exit 1
fi

for cmd in curl readelf ldd tar sha256sum find; do
  command -v "$cmd" >/dev/null 2>&1 || {
    echo "Required command not found: $cmd" >&2
    exit 1
  }
done

download_verified() {
  local url="$1"
  local dest="$2"
  local expected_sha="$3"
  if [[ -f "$dest" ]]; then
    local existing_sha
    existing_sha="$(sha256sum "$dest" | awk '{print $1}')"
    if [[ "$existing_sha" == "$expected_sha" ]]; then
      chmod +x "$dest"
      return 0
    fi
    rm -f "$dest"
  fi
  echo "Downloading $(basename "$dest")..."
  curl -fsSL --retry 3 --retry-delay 2 "$url" -o "$dest"
  local actual_sha
  actual_sha="$(sha256sum "$dest" | awk '{print $1}')"
  if [[ "$actual_sha" != "$expected_sha" ]]; then
    echo "SHA-256 mismatch for $dest: expected $expected_sha, got $actual_sha" >&2
    rm -f "$dest"
    exit 1
  fi
  chmod +x "$dest"
}

APP_BIN="${BUILD_DIR}/ClassTopLand-Next"
ELA_SO="${BUILD_DIR}/third_party/ElaWidgetTools-Plus/ElaWidgetTools/libElaWidgetTools.so"
CURL_LICENSE="${BUILD_DIR}/LICENSE.libcurl.txt"
DESKTOP_SRC="${REPO_DIR}/packaging/linux/classtopland-next.desktop"
ICON_SRC="${REPO_DIR}/res/images/icon.png"

for required in "$APP_BIN" "$ELA_SO" "$CURL_LICENSE" "$DESKTOP_SRC" "$ICON_SRC"; do
  [[ -f "$required" ]] || {
    echo "Required build input missing: $required" >&2
    exit 1
  }
done

QT_PLUGINS_DIR="${QT_ROOT}/plugins"
[[ -d "$QT_PLUGINS_DIR" ]] || {
  echo "Qt plugins directory not found: $QT_PLUGINS_DIR" >&2
  exit 1
}

# Make Qt's own lib directory visible to ldd and linuxdeploy when Qt is not
# installed in a system library path (e.g., aqtinstall SDK in CI).
if [[ -d "${QT_ROOT}/lib" ]]; then
  export LD_LIBRARY_PATH="${QT_ROOT}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi

LINUXDEPLOY="${TOOLS_DIR}/linuxdeploy-x86_64.AppImage"
download_verified "$LINUXDEPLOY_URL" "$LINUXDEPLOY" "$LINUXDEPLOY_SHA256"

STAGE_ROOT="${OUTPUT_DIR}/_stage"
APPDIR="${STAGE_ROOT}/AppDir"
rm -rf "$STAGE_ROOT"
mkdir -p \
  "${APPDIR}/usr/bin" \
  "${APPDIR}/usr/lib" \
  "${APPDIR}/usr/plugins" \
  "${APPDIR}/usr/share/applications" \
  "${APPDIR}/usr/share/icons/hicolor/256x256/apps" \
  "${APPDIR}/usr/share/licenses/ClassTopLand-Next"

cp -a "$APP_BIN" "${APPDIR}/usr/bin/ClassTopLand-Next"
chmod 755 "${APPDIR}/usr/bin/ClassTopLand-Next"
cp -aL "$ELA_SO" "${APPDIR}/usr/lib/libElaWidgetTools.so"
cp -a "$CURL_LICENSE" "${APPDIR}/usr/share/licenses/ClassTopLand-Next/LICENSE.libcurl.txt"
cp -a "$DESKTOP_SRC" "${APPDIR}/usr/share/applications/classtopland-next.desktop"

cat > "${APPDIR}/usr/bin/qt.conf" <<'EOF'
[Paths]
Prefix = ..
Plugins = plugins
Libraries = lib
EOF

ICON_OUT="${APPDIR}/usr/share/icons/hicolor/256x256/apps/classtopland-next.png"
"$PYTHON_BIN" - "$ICON_SRC" "$ICON_OUT" <<'PY'
import sys
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
with Image.open(src) as img:
    img = img.convert("RGBA")
    img.thumbnail((256, 256), Image.Resampling.LANCZOS)
    canvas = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    canvas.paste(img, ((256 - img.width) // 2, (256 - img.height) // 2))
    canvas.save(dst, format="PNG")
PY

# Copy an explicit allowlist of Qt plugins instead of letting linuxdeploy-plugin-qt
# sweep in unrelated system plugins (e.g., kimageformats, virtualkeyboard, mock TTS).
DEPLOY_PLUGIN_ARGS=()
copy_plugin_if_exists() {
  local rel="$1"
  local mode="${2:-required}"
  local src="${QT_PLUGINS_DIR}/${rel}"
  if [[ ! -f "$src" ]]; then
    return 0
  fi
  local missing
  missing="$(LC_ALL=C ldd "$src" 2>/dev/null | awk '/=> not found/ {print $1}')"
  if [[ -n "$missing" && "$mode" == "host_tts" ]]; then
    if echo "$missing" | grep -Eqv '^(libspeechd\.so|libflite)'; then
      echo "INFO: Skipping optional plugin ${rel} (missing: ${missing//$'\n'/, })"
      return 0
    fi
    local dst="${APPDIR}/usr/plugins/${rel}"
    mkdir -p "$(dirname "$dst")"
    cp -aL "$src" "$dst"
    if command -v patchelf >/dev/null 2>&1; then
      patchelf --set-rpath '$ORIGIN/../../lib' "$dst" || true
    fi
    echo "INFO: Bundled ${rel} without host-provided backend libs: ${missing//$'\n'/, }"
    return 0
  fi
  if [[ -n "$missing" && "$mode" == "optional" ]]; then
    echo "INFO: Skipping optional plugin ${rel} (missing: ${missing//$'\n'/, })"
    return 0
  fi
  local dst="${APPDIR}/usr/plugins/${rel}"
  mkdir -p "$(dirname "$dst")"
  cp -aL "$src" "$dst"
  DEPLOY_PLUGIN_ARGS+=("--deploy-deps-only=${dst}")
}

copy_plugin_if_exists "platforms/libqxcb.so"
for plugin in "${QT_PLUGINS_DIR}"/xcbglintegrations/*.so; do
  [[ -f "$plugin" ]] && copy_plugin_if_exists "xcbglintegrations/$(basename "$plugin")"
done

for rel in \
  "imageformats/libqgif.so" \
  "imageformats/libqico.so" \
  "imageformats/libqjpeg.so" \
  "imageformats/libqsvg.so" \
  "iconengines/libqsvgicon.so" \
  "tls/libqopensslbackend.so" \
  "tls/libqcertonlybackend.so"; do
  copy_plugin_if_exists "$rel"
done

for rel in \
  "imageformats/libqwebp.so" \
  "platforminputcontexts/libcomposeplatforminputcontextplugin.so" \
  "platforminputcontexts/libibusplatforminputcontextplugin.so"; do
  copy_plugin_if_exists "$rel" optional
done

for rel in \
  "texttospeech/libqtexttospeech_speechd.so" \
  "texttospeech/libqtexttospeech_flite.so"; do
  copy_plugin_if_exists "$rel" host_tts
done

if [[ -f "${QT_PLUGINS_DIR}/multimedia/libffmpegmediaplugin.so" ]]; then
  copy_plugin_if_exists "multimedia/libffmpegmediaplugin.so"
elif [[ -f "${QT_PLUGINS_DIR}/multimedia/libgstreamermediaplugin.so" ]]; then
  copy_plugin_if_exists "multimedia/libgstreamermediaplugin.so"
fi

# Bundle Wayland Qt plugins only when the executable actually links Qt6WaylandClient.
if ldd "$APP_BIN" | grep -q 'libQt6WaylandClient\.so'; then
  for group in platforms wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
    for plugin in "${QT_PLUGINS_DIR}/${group}"/*wayland*.so "${QT_PLUGINS_DIR}/${group}"/*.so; do
      [[ -f "$plugin" ]] || continue
      name="$(basename "$plugin")"
      if [[ "$group" == "platforms" && "$name" != *wayland* ]]; then
        continue
      fi
      copy_plugin_if_exists "${group}/${name}"
    done
  done
fi

# Bundle KF6WindowSystem backend plugins (blur/contrast on KDE Wayland & X11)
# whenever the executable links libKF6WindowSystem.
if ldd "$APP_BIN" | grep -q 'libKF6WindowSystem\.so'; then
  for plugin in "${QT_PLUGINS_DIR}"/kf6/kwindowsystem/*.so; do
    [[ -f "$plugin" ]] || continue
    copy_plugin_if_exists "kf6/kwindowsystem/$(basename "$plugin")"
  done
fi

# Ensure OpenSSL libraries linked directly by the executable (e.g. static libcurl)
# are bundled so newer distros with only OpenSSL 3 still run this binary.
ensure_linked_lib_bundled() {
  local pattern="$1"
  while IFS= read -r line; do
    local soname resolved
    soname="$(echo "$line" | awk '{print $1}')"
    resolved="$(echo "$line" | awk '{print $3}')"
    if [[ -n "$resolved" && -f "$resolved" && ! -e "${APPDIR}/usr/lib/${soname}" ]]; then
      echo "Bundling ${soname} from ${resolved}"
      cp -aL "$resolved" "${APPDIR}/usr/lib/${soname}"
      DEPLOY_PLUGIN_ARGS+=("--deploy-deps-only=${APPDIR}/usr/lib/${soname}")
    fi
  done < <(LC_ALL=C ldd "$APP_BIN" | grep -E "^\s*${pattern}\s+=>\s+/" || true)
}

ensure_linked_lib_bundled 'libssl\.so\..+'
ensure_linked_lib_bundled 'libcrypto\.so\..+'

PKG_BASENAME="ClassTopLand-Next-alpha-build_${BUILD_NUMBER}-x86_64"
APPIMAGE_PATH="${OUTPUT_DIR}/${PKG_BASENAME}.AppImage"
TARBALL_PATH="${OUTPUT_DIR}/${PKG_BASENAME}.tar.gz"
rm -f "$APPIMAGE_PATH" "$TARBALL_PATH"

export ARCH="x86_64"
export APPIMAGE_EXTRACT_AND_RUN="1"
# linuxdeploy bundles an older strip that rejects modern .relr.dyn sections.
export NO_STRIP="${NO_STRIP:-1}"
export LDAI_OUTPUT="$APPIMAGE_PATH"
export OUTPUT="$APPIMAGE_PATH"
export PATH="${TOOLS_DIR}:${PATH}"

# Deduplicate --deploy-deps-only arguments in case a glob matched twice.
mapfile -t UNIQUE_DEPLOY_ARGS < <(printf '%s\n' "${DEPLOY_PLUGIN_ARGS[@]}" | awk '!seen[$0]++')

"$LINUXDEPLOY" \
  --appdir "$APPDIR" \
  --executable "${APPDIR}/usr/bin/ClassTopLand-Next" \
  --library "${APPDIR}/usr/lib/libElaWidgetTools.so" \
  --desktop-file "${APPDIR}/usr/share/applications/classtopland-next.desktop" \
  --icon-file "$ICON_OUT" \
  "${UNIQUE_DEPLOY_ARGS[@]}"

# Fail early if host-coupled core/graphics libraries were accidentally bundled.
FORBIDDEN_LIBS=(
  "libc.so.6"
  "libm.so.6"
  "libpthread.so.0"
  "libdl.so.2"
  "librt.so.1"
  "ld-linux-x86-64.so.2"
  "libstdc++.so.6"
  "libGL.so.1"
  "libGLX.so.0"
  "libEGL.so.1"
  "libGLdispatch.so.0"
  "libOpenGL.so.0"
  "libdrm.so.2"
)
for lib in "${FORBIDDEN_LIBS[@]}"; do
  if [[ -e "${APPDIR}/usr/lib/${lib}" ]]; then
    echo "ERROR: Forbidden host library was bundled: usr/lib/${lib}" >&2
    exit 1
  fi
done

# Stage libOpenGL.so.0 as an opt-in fallback for distros without libopengl0 (e.g. Deepin 20).
# It is a pure GLVND frontend wrapper and is only loaded by AppRun when the host lacks it.
FALLBACK_LIB_DIR="${APPDIR}/usr/lib-fallback"
OPENGL_SRC=""
for ldcfg in "$(command -v ldconfig 2>/dev/null || true)" /sbin/ldconfig; do
  if [[ -n "$ldcfg" && -x "$ldcfg" ]]; then
    OPENGL_SRC="$("$ldcfg" -p 2>/dev/null | awk '/libOpenGL\.so\.0 \(libc6,x86-64\)/ {print $NF; exit}' || true)"
    [[ -n "$OPENGL_SRC" && -f "$OPENGL_SRC" ]] && break
  fi
done
if [[ -z "$OPENGL_SRC" || ! -f "$OPENGL_SRC" ]]; then
  for candidate in \
    /usr/lib64/libOpenGL.so.0 \
    /usr/lib/x86_64-linux-gnu/libOpenGL.so.0 \
    /lib64/libOpenGL.so.0 \
    /lib/x86_64-linux-gnu/libOpenGL.so.0 \
    /usr/lib/libOpenGL.so.0; do
    if [[ -f "$candidate" ]]; then
      OPENGL_SRC="$candidate"
      break
    fi
  done
fi
if [[ -z "$OPENGL_SRC" || ! -f "$OPENGL_SRC" ]]; then
  echo "ERROR: libOpenGL.so.0 not found on build host; install libglvnd-opengl (or libopengl0)" >&2
  exit 1
fi
OPENGL_REAL="$(readlink -f "$OPENGL_SRC")"
mapfile -t OPENGL_NEEDED < <(LC_ALL=C readelf -d "$OPENGL_REAL" | sed -n 's/.*Shared library: \[\([^]]*\)\].*/\1/p')
for dep in "${OPENGL_NEEDED[@]}"; do
  case "$dep" in
    libGLdispatch.so.0|libc.so.6|libdl.so.2|libpthread.so.0|libm.so.6) ;;
    *)
      echo "ERROR: Refusing to stage fallback libOpenGL.so.0 with unexpected dependency: ${dep}" >&2
      exit 1
      ;;
  esac
done
mkdir -p "$FALLBACK_LIB_DIR"
cp -L "$OPENGL_REAL" "${FALLBACK_LIB_DIR}/libOpenGL.so.0"
chmod 0755 "${FALLBACK_LIB_DIR}/libOpenGL.so.0"

# Replace AppRun with a wrapper that appends usr/lib-fallback only when the host lacks libOpenGL.so.0.
rm -f "${APPDIR}/AppRun"
cat > "${APPDIR}/AppRun" <<'EOF'
#!/bin/sh
set -e
APPDIR="$(dirname "$(readlink -f "$0")")"
has_host_opengl() {
  for ldcfg in "$(command -v ldconfig 2>/dev/null || true)" /sbin/ldconfig; do
    if [ -n "$ldcfg" ] && [ -x "$ldcfg" ]; then
      if "$ldcfg" -p 2>/dev/null | grep -q 'libOpenGL\.so\.0.*x86-64'; then
        return 0
      fi
    fi
  done
  for p in \
    /usr/lib/x86_64-linux-gnu/libOpenGL.so.0 \
    /lib/x86_64-linux-gnu/libOpenGL.so.0 \
    /usr/lib64/libOpenGL.so.0 \
    /lib64/libOpenGL.so.0 \
    /usr/lib/libOpenGL.so.0; do
    [ -e "$p" ] && return 0
  done
  return 1
}
if [ -f "${APPDIR}/usr/lib-fallback/libOpenGL.so.0" ] && ! has_host_opengl; then
  export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:+${LD_LIBRARY_PATH}:}${APPDIR}/usr/lib-fallback"
fi
exec "${APPDIR}/usr/bin/ClassTopLand-Next" "$@"
EOF
chmod 0755 "${APPDIR}/AppRun"

# Verify required files and critical Qt plugins.
REQUIRED_IN_APPDIR=(
  "AppRun"
  "usr/bin/ClassTopLand-Next"
  "usr/bin/qt.conf"
  "usr/lib/libElaWidgetTools.so"
  "usr/lib-fallback/libOpenGL.so.0"
  "usr/share/licenses/ClassTopLand-Next/LICENSE.libcurl.txt"
  "usr/share/applications/classtopland-next.desktop"
  "usr/share/icons/hicolor/256x256/apps/classtopland-next.png"
  "usr/plugins/platforms/libqxcb.so"
  "usr/plugins/tls/libqopensslbackend.so"
)
for rel in "${REQUIRED_IN_APPDIR[@]}"; do
  if [[ ! -e "${APPDIR}/${rel}" ]]; then
    echo "ERROR: Required file missing from AppDir: ${rel}" >&2
    exit 1
  fi
done

if ! find "${APPDIR}/usr/plugins/multimedia" -maxdepth 1 -name 'lib*.so' 2>/dev/null | grep -q .; then
  echo "ERROR: No Qt multimedia backend plugin found in AppDir/usr/plugins/multimedia" >&2
  exit 1
fi
if ! find "${APPDIR}/usr/plugins/texttospeech" -maxdepth 1 -name 'lib*.so' 2>/dev/null | grep -q .; then
  echo "WARNING: No Qt texttospeech plugin found in AppDir/usr/plugins/texttospeech" >&2
fi

echo "=== Bundled OpenSSL / FFmpeg libraries ==="
find "${APPDIR}/usr/lib" -maxdepth 1 \( -name 'libssl.so*' -o -name 'libcrypto.so*' -o -name 'libav*.so*' -o -name 'libsw*.so*' \) | sort || true
echo "=== OpenSSL references in libqopensslbackend.so ==="
if command -v strings >/dev/null 2>&1; then
  strings "${APPDIR}/usr/plugins/tls/libqopensslbackend.so" | grep -E 'OpenSSL [0-9]|built with OpenSSL|^lib(ssl|crypto)\.' | sort -u || true
fi
echo "=== Bundled Qt plugins ==="
find "${APPDIR}/usr/plugins" -maxdepth 2 -name '*.so' | sort

# Compatibility gate: check maximum GLIBC_, GLIBCXX_, and CXXABI_ symbol versions
# required by all bundled ELF binaries and plugins.
echo "=== ELF symbol version compatibility gate ==="
"$PYTHON_BIN" - "$APPDIR" "$MAX_GLIBC" "$MAX_GLIBCXX" "$MAX_CXXABI" <<'PY'
import os
import re
import subprocess
import sys

appdir, max_glibc, max_glibcxx, max_cxxabi = sys.argv[1:5]

def parse_ver(text):
    return tuple(int(part) for part in text.split("."))

def is_elf(path):
    if os.path.islink(path) or not os.path.isfile(path):
        return False
    with open(path, "rb") as fh:
        return fh.read(4) == b"\x7fELF"

limits = {
    "GLIBC": (max_glibc, parse_ver(max_glibc)),
    "GLIBCXX": (max_glibcxx, parse_ver(max_glibcxx)),
    "CXXABI": (max_cxxabi, parse_ver(max_cxxabi)),
}
pattern = re.compile(r"\b(GLIBC|GLIBCXX|CXXABI)_([0-9]+(?:\.[0-9]+)*)\b")
highest = {k: ("0", (0,), "") for k in limits}
violations = []

c_env = os.environ.copy()
c_env["LC_ALL"] = "C"

for root, _, files in os.walk(appdir):
    for name in sorted(files):
        full = os.path.join(root, name)
        if not is_elf(full):
            continue
        rel = os.path.relpath(full, appdir)
        out = subprocess.check_output(
            ["readelf", "-V", "--wide", full],
            env=c_env,
            stderr=subprocess.DEVNULL,
            text=True,
            errors="ignore",
        )
        in_needs = False
        file_max = {}
        for line in out.splitlines():
            if line.startswith("Version needs section"):
                in_needs = True
                continue
            if in_needs and line and not line[0].isspace():
                in_needs = False
            if not in_needs:
                continue
            for kind, ver_str in pattern.findall(line):
                ver = parse_ver(ver_str)
                if ver > highest[kind][1]:
                    highest[kind] = (ver_str, ver, rel)
                if kind not in file_max or ver > file_max[kind][1]:
                    file_max[kind] = (ver_str, ver)
        for kind, (ver_str, ver) in file_max.items():
            limit_str, limit_ver = limits[kind]
            if ver > limit_ver:
                violations.append(f"{rel}: requires {kind}_{ver_str} (limit {kind}_{limit_str})")

for kind in ("GLIBC", "GLIBCXX", "CXXABI"):
    ver_str, _, where = highest[kind]
    print(f"Max {kind}: {ver_str} (limit {limits[kind][0]}) [{where or 'none'}]")

if violations:
    print("ERROR: Compatibility gate failed:", file=sys.stderr)
    for item in violations:
        print(f"  - {item}", file=sys.stderr)
    sys.exit(1)
PY

# Verify no unexpected unresolved dynamic libraries remain.
echo "=== Unresolved shared library check ==="
"$PYTHON_BIN" - "$APPDIR" <<'PY'
import os
import re
import subprocess
import sys

appdir = sys.argv[1]
env = os.environ.copy()
env["LC_ALL"] = "C"
env["LD_LIBRARY_PATH"] = os.path.join(appdir, "usr", "lib")

# Libraries intentionally provided by the host OS or optional runtime backends.
allowed_missing = re.compile(
    r"^(libGL\.so|libGLX\.so|libEGL\.so|libGLdispatch\.so|libOpenGL\.so|libdrm\.so|libgbm\.so|libvulkan\.so|"
    r"libwayland-|libva\.so|libvdpau\.so|libcuda\.so|libnvidia-|libfdk-aac\.so|libjack\.so|libpipewire-|"
    r"libspeechd\.so|libflite)"
)

def is_elf(path):
    if os.path.islink(path) or not os.path.isfile(path):
        return False
    with open(path, "rb") as fh:
        return fh.read(4) == b"\x7fELF"

unexpected = []
for root, _, files in os.walk(appdir):
    for name in sorted(files):
        full = os.path.join(root, name)
        if not is_elf(full):
            continue
        rel = os.path.relpath(full, appdir)
        proc = subprocess.run(["ldd", full], env=env, capture_output=True, text=True, errors="ignore")
        for line in proc.stdout.splitlines():
            if "=> not found" not in line:
                continue
            lib = line.strip().split()[0]
            if allowed_missing.match(lib):
                print(f"INFO: Host/optional missing for {rel}: {lib}")
            else:
                unexpected.append(f"{rel}: {lib}")

if unexpected:
    print("ERROR: Unexpected unresolved shared libraries:", file=sys.stderr)
    for item in unexpected:
        print(f"  - {item}", file=sys.stderr)
    sys.exit(1)
PY

# Package AppImage from the verified AppDir.
"$LINUXDEPLOY" --appdir "$APPDIR" --output appimage
if [[ ! -f "$APPIMAGE_PATH" ]]; then
  generated="$(find "$PWD" "$OUTPUT_DIR" -maxdepth 1 -name '*.AppImage' ! -path "$TOOLS_DIR/*" -print -quit)"
  if [[ -n "$generated" && -f "$generated" ]]; then
    mv "$generated" "$APPIMAGE_PATH"
  else
    echo "ERROR: Expected AppImage was not created: $APPIMAGE_PATH" >&2
    exit 1
  fi
fi
chmod +x "$APPIMAGE_PATH"

# Smoke-test AppImage extraction in the FUSE-free container.
EXTRACT_TEST_DIR="${STAGE_ROOT}/extract-test"
mkdir -p "$EXTRACT_TEST_DIR"
(
  cd "$EXTRACT_TEST_DIR"
  "$APPIMAGE_PATH" --appimage-extract >/dev/null
  test -x squashfs-root/AppRun
  grep -q 'usr/lib-fallback' squashfs-root/AppRun
  test -f squashfs-root/usr/lib-fallback/libOpenGL.so.0
  test ! -e squashfs-root/usr/lib/libOpenGL.so.0
  test -x squashfs-root/usr/bin/ClassTopLand-Next
  test -f squashfs-root/usr/share/applications/classtopland-next.desktop
)

# Package the exact same verified AppDir as a .tar.gz fallback for FUSE-free systems.
TAR_STAGE="${STAGE_ROOT}/${PKG_BASENAME}"
cp -a "$APPDIR" "$TAR_STAGE"
tar -C "$STAGE_ROOT" -czf "$TARBALL_PATH" "$PKG_BASENAME"

# Smoke-test tarball contents.
tar -tzf "$TARBALL_PATH" | grep -Fx "${PKG_BASENAME}/AppRun" >/dev/null
tar -tzf "$TARBALL_PATH" | grep -Fx "${PKG_BASENAME}/usr/lib-fallback/libOpenGL.so.0" >/dev/null

rm -rf "$STAGE_ROOT"
ls -lh "$APPIMAGE_PATH" "$TARBALL_PATH"
