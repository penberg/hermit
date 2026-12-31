#!/bin/sh
# POSIX installer for Hermit compiler toolchains.
#
# Layout under $HOME/.hermit (or --root DIR):
#   toolchains/v<ver>/bin/hermit
#   toolchains/v<ver>/share/hermit/{prelude,std,runtime}
#   default -> toolchains/v<ver>
#   bin/hermit -> ../default/bin/hermit
#
# Verifies SHA-256 against SHA256SUMS.txt fail-closed before extracting,
# validates archive entries (no absolute paths, '..', symlinks, or devices),
# smoke-runs `hermit --version`, and publishes atomically.
set -eu

say() { printf '%s\n' "$*"; }
err() { printf 'hermit-install: %s\n' "$*" >&2; }
die() { err "$*"; exit 1; }

usage() {
  cat <<'EOF'
usage: install.sh [options]
  --version VER      Install exact X.Y.Z version (or "latest"; default: HERMIT_VERSION or latest)
  --repo OWNER/REPO  GitHub release repository (default: HERMIT_REPO or penberg/hermit)
  --root DIR         Install root directory (default: HERMIT_HOME or $HOME/.hermit)
  --archive FILE     Install from a local .tar.gz archive instead of downloading
  --checksums FILE   Local SHA256SUMS.txt to verify --archive against
  --no-default       Install into toolchains/v<ver> without updating default/bin symlinks
  -h, --help         Show this help
EOF
}

is_semver() {
  case "$1" in
    *[!0-9.]*|""|.*|*.|*..*) return 1 ;;
  esac
  old_ifs=$IFS
  IFS=.
  # shellcheck disable=SC2086
  set -- $1
  IFS=$old_ifs
  [ $# -eq 3 ] || return 1
  for seg in "$1" "$2" "$3"; do
    case "$seg" in
      ""|0[0-9]*) return 1 ;;
    esac
  done
  return 0
}

detect_target() {
  os=$(uname -s) || die "failed to detect OS"
  arch=$(uname -m) || die "failed to detect CPU architecture"
  case "$arch" in
    x86_64|amd64) arch=x86_64 ;;
    aarch64|arm64) arch=aarch64 ;;
    *) die "unsupported CPU architecture: $arch (supported: x86_64, aarch64)" ;;
  esac
  case "$os" in
    Linux) printf '%s-linux\n' "$arch" ;;
    Darwin) printf '%s-macos\n' "$arch" ;;
    *) die "unsupported OS: $os (supported: Linux, macOS)" ;;
  esac
}

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print tolower($1)}'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$1" | awk '{print tolower($1)}'
  else
    die "neither sha256sum nor shasum is available on PATH"
  fi
}

lookup_checksum() {
  sums_file=$1
  want_name=$2
  found=""
  while IFS= read -r raw_line || [ -n "$raw_line" ]; do
    line=$(printf '%s' "$raw_line" | tr -d '\r')
    [ -n "$line" ] || continue
    digest=$(printf '%s' "$line" | cut -c1-64)
    sep=$(printf '%s' "$line" | cut -c65-66)
    name=$(printf '%s' "$line" | cut -c67-)
    [ "${#digest}" -eq 64 ] || die "malformed SHA256SUMS.txt line"
    case "$digest" in
      *[!0-9a-fA-F]*) die "malformed SHA256SUMS.txt digest" ;;
    esac
    [ "$sep" = "  " ] || die "malformed SHA256SUMS.txt separator"
    if [ "$name" = "$want_name" ]; then
      lower=$(printf '%s' "$digest" | tr 'A-F' 'a-f')
      if [ -n "$found" ] && [ "$found" != "$lower" ]; then
        die "conflicting checksums for $want_name in SHA256SUMS.txt"
      fi
      found=$lower
    fi
  done < "$sums_file"
  [ -n "$found" ] || die "missing checksum for $want_name in SHA256SUMS.txt"
  printf '%s\n' "$found"
}

validate_tar_members() {
  archive=$1
  expected_root=$2
  listing=$(tar -tvzf "$archive") || die "failed to inspect archive $archive"
  printf '%s\n' "$listing" | while IFS= read -r line; do
    [ -n "$line" ] || continue
    kind=$(printf '%s' "$line" | cut -c1)
    case "$kind" in
      -|d) ;;
      *) die "refusing archive with non-regular entry: $line" ;;
    esac
  done
  names=$(tar -tzf "$archive") || die "failed to list archive $archive"
  printf '%s\n' "$names" | while IFS= read -r entry; do
    [ -n "$entry" ] || continue
    case "$entry" in
      /*|*/../*|../*|*/..|..) die "refusing unsafe archive path: $entry" ;;
      "$expected_root"|"$expected_root"/*) ;;
      *) die "unexpected archive path outside $expected_root/: $entry" ;;
    esac
  done
}

fetch_url() {
  url=$1
  dest=$2
  command -v curl >/dev/null 2>&1 || die "curl is required to download Hermit releases"
  curl -fsSL --proto '=https' --tlsv1.2 --connect-timeout 15 --max-time 300 "$url" -o "$dest" ||
    die "failed to download $url"
}

resolve_latest_version() {
  repo=$1
  api_url="https://api.github.com/repos/$repo/releases/latest"
  tmp_json=$work/latest.json
  fetch_url "$api_url" "$tmp_json"
  tag=$(sed -n 's/.*"tag_name"[[:space:]]*:[[:space:]]*"v\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)".*/\1/p' "$tmp_json" | head -n 1)
  [ -n "$tag" ] || die "could not determine latest release version from $api_url"
  printf '%s\n' "$tag"
}

version=${HERMIT_VERSION:-latest}
repo=${HERMIT_REPO:-penberg/hermit}
root=${HERMIT_HOME:-$HOME/.hermit}
local_archive=""
local_checksums=""
set_default=1

while [ $# -gt 0 ]; do
  case "$1" in
    --version)
      [ $# -ge 2 ] || die "--version requires a value"
      version=$2
      shift 2
      ;;
    --repo)
      [ $# -ge 2 ] || die "--repo requires a value"
      repo=$2
      shift 2
      ;;
    --root)
      [ $# -ge 2 ] || die "--root requires a value"
      root=$2
      shift 2
      ;;
    --archive)
      [ $# -ge 2 ] || die "--archive requires a value"
      local_archive=$2
      shift 2
      ;;
    --checksums)
      [ $# -ge 2 ] || die "--checksums requires a value"
      local_checksums=$2
      shift 2
      ;;
    --no-default)
      set_default=0
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      die "unknown option: $1"
      ;;
  esac
done

case "$version" in
  v*) version=${version#v} ;;
esac

target=$(detect_target)
work=$(mktemp -d "${TMPDIR:-/tmp}/hermit-install.XXXXXX") || die "failed to create temp directory"
cleanup() {
  rm -rf "$work"
}
trap cleanup EXIT HUP INT TERM

if [ -n "$local_archive" ]; then
  [ -f "$local_archive" ] || die "archive not found: $local_archive"
  [ -n "$local_checksums" ] || die "--archive requires --checksums SHA256SUMS.txt"
  [ -f "$local_checksums" ] || die "checksums file not found: $local_checksums"
  archive_name=$(basename "$local_archive")
  if [ "$version" = "latest" ]; then
    version=$(printf '%s' "$archive_name" | sed -n 's/^hermit-\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)-.*\.tar\.gz$/\1/p')
    [ -n "$version" ] || die "could not infer version from $archive_name; pass --version X.Y.Z"
  fi
  is_semver "$version" || die "invalid version: $version"
  archive_path=$local_archive
  sums_path=$local_checksums
else
  if [ "$version" = "latest" ]; then
    version=$(resolve_latest_version "$repo")
  fi
  is_semver "$version" || die "invalid version: $version"
  archive_name="hermit-$version-$target.tar.gz"
  base_url="https://github.com/$repo/releases/download/v$version"
  archive_path=$work/$archive_name
  sums_path=$work/SHA256SUMS.txt
  say "Downloading Hermit $version ($target)..."
  fetch_url "$base_url/SHA256SUMS.txt" "$sums_path"
  fetch_url "$base_url/$archive_name" "$archive_path"
fi

expected_sha=$(lookup_checksum "$sums_path" "$archive_name")
actual_sha=$(sha256_of "$archive_path")
[ "$actual_sha" = "$expected_sha" ] || die "SHA-256 mismatch for $archive_name (expected $expected_sha, got $actual_sha)"

top_name="hermit-$version-$target"
validate_tar_members "$archive_path" "$top_name"

mkdir -p "$root/toolchains" "$root/bin"
stage=$(mktemp -d "$root/toolchains/.stage-$version.XXXXXX") || die "failed to create staging dir"
cleanup() {
  rm -rf "$work" "$stage"
}
tar -xzf "$archive_path" -C "$stage" || die "failed to extract $archive_path"

extracted="$stage/$top_name"
[ -x "$extracted/bin/hermit" ] || die "archive is missing executable bin/hermit"
got_ver=$("$extracted/bin/hermit" --version 2>/dev/null | head -n 1) || die "staged hermit binary failed to execute"
[ "$got_ver" = "hermit $version" ] || die "staged binary reported '$got_ver', expected 'hermit $version'"

dest="$root/toolchains/v$version"
if [ -e "$dest" ]; then
  backup="$root/toolchains/.old-v$version.$$"
  mv "$dest" "$backup"
  mv "$extracted" "$dest"
  rm -rf "$backup"
else
  mv "$extracted" "$dest"
fi

if [ "$set_default" = 1 ]; then
  ln -sfn "toolchains/v$version" "$root/default.tmp.$$"
  mv -f "$root/default.tmp.$$" "$root/default"
  if [ -e "$root/bin/hermit" ] && [ ! -L "$root/bin/hermit" ]; then
    die "refusing to overwrite non-symlink file at $root/bin/hermit"
  fi
  ln -sfn "../default/bin/hermit" "$root/bin/hermit.tmp.$$"
  mv -f "$root/bin/hermit.tmp.$$" "$root/bin/hermit"
fi

say "Installed Hermit $version to $dest"
if [ "$set_default" = 1 ]; then
  case ":${PATH:-}:" in
    *":$root/bin:"*) ;;
    *)
      say ""
      say "Add Hermit to your PATH:"
      say "  export PATH=\"$root/bin:\$PATH\""
      ;;
  esac
fi
say ""
say "Prerequisites: clang (for 'hermit build') and optionally z3 (for 'hermit verify')."
