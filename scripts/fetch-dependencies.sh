#!/usr/bin/env bash
# fetch-dependencies.sh | scripts/fetch-dependencies.sh | rev 0.1.0
set -euo pipefail

repo_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
vendor_dir="$repo_dir/vendor"
archive_dir=

usage() {
  printf '%s\n' 'Usage: scripts/fetch-dependencies.sh [--vendor-dir DIR] [--archive-dir DIR]'
  printf '%s\n' 'With --archive-dir, read archives from DIR without downloading.'
  printf '%s\n' 'Verified archives placed directly in the vendor directory are removed after extraction.'
}

fail() {
  printf 'fetch-dependencies: %s\n' "$*" >&2
  exit 1
}

while (($#)); do
  case "$1" in
    --vendor-dir|--archive-dir)
      [[ $# -ge 2 && -n "$2" && "$2" != --* ]] || fail "missing directory for $1"
      if [[ "$1" == --vendor-dir ]]; then
        vendor_dir=$2
      else
        archive_dir=$2
      fi
      shift 2
      ;;
    --help|-h)
      usage
      exit 0
      ;;
    *)
      usage >&2
      fail "unexpected argument $1"
      ;;
  esac
done

if [[ -n "$archive_dir" && ! -d "$archive_dir" ]]; then
  fail "archive directory does not exist: $archive_dir"
fi
mkdir -p -- "$vendor_dir"
vendor_dir=$(CDPATH='' cd -- "$vendor_dir" && pwd -P)
stage=$(mktemp -d "$vendor_dir/.connectcpp-deps.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
case $(uname -s) in
  MINGW*|MSYS*) extract_symlinks_last=true ;;
  *) extract_symlinks_last=false ;;
esac

has_source() {
  local destination=$1 digest=$2 marker="$1/.connectcpp-source.sha256"
  [[ -d "$destination" && ! -L "$destination" && -f "$marker" &&
     ! -L "$marker" && "$(<"$marker")" == "$digest" ]]
}

has_digest() {
  local result
  result=$(sha256sum 2>/dev/null < "$1") || return 1
  [[ "${result%% *}" == "$2" ]]
}

remove_vendor_archives() {
  local digest=$1 filename path
  shift
  for filename in "$@"; do
    [[ -n "$filename" ]] || continue
    path="$vendor_dir/$filename"
    if [[ -f "$path" ]] && has_digest "$path" "$digest"; then
      rm -f -- "$path"
    fi
  done
}

extract_archive() {
  local archive=$1 links="$stage/.symlink-paths"
  local flags=(--no-same-owner --no-same-permissions -xzf "$archive" -C "$stage")
  if "$extract_symlinks_last"; then
    # MSYS2 normally copies symlink targets, which must exist first.
    LC_ALL=C tar --numeric-owner --full-time --quoting-style=literal -tvzf "$archive" |
      sed -nE '/^l/s/^([^[:blank:]]+[[:blank:]]+){5}(.*) -> .*$/\2/p' > "$links"
    if [[ -s "$links" ]]; then
      tar "${flags[@]}" --anchored --no-wildcards --exclude-from="$links"
      tar "${flags[@]}" --no-wildcards --no-recursion --verbatim-files-from --files-from="$links"
      return
    fi
  fi
  tar "${flags[@]}"
}

fetch_source() {
  local digest=$1 directory=$2 url=$3 alternate=${4:-}
  local filename="$directory.tar.gz" destination="$vendor_dir/$directory"
  local archive="$stage/$filename" input_dir="${archive_dir:-$vendor_dir}"
  local input="$input_dir/$filename"
  if has_source "$destination" "$digest"; then
    remove_vendor_archives "$digest" "$filename" "$alternate"
    printf 'Using %s\n' "$destination"
    return
  fi
  if [[ -e "$destination" || -L "$destination" ]]; then
    fail "existing source does not match the archive pin: $destination"
  fi

  if [[ ! -e "$input" && -n "$alternate" ]]; then
    input="$input_dir/$alternate"
  fi
  if [[ -f "$input" ]]; then
    if ! cp -- "$input" "$archive"; then
      has_source "$destination" "$digest" || fail "cannot stage $input"
      printf 'Using %s\n' "$destination"
      return
    fi
  elif [[ -n "$archive_dir" ]]; then
    fail "archive missing from $archive_dir: $filename"
  else
    printf 'Downloading %s\n' "$filename"
    curl --disable --fail --silent --show-error --location --retry 3 \
      --proto '=https' --proto-redir '=https' --tlsv1.2 \
      --connect-timeout 15 --max-time 300 --output "$archive" "$url"
  fi

  has_digest "$archive" "$digest" || fail "SHA-256 mismatch for $filename"
  extract_archive "$archive"
  rm -- "$archive"
  [[ -d "$stage/$directory" && ! -L "$stage/$directory" ]] ||
    fail "expected source directory missing from $filename: $directory"
  printf '%s\n' "$digest" > "$stage/$directory/.connectcpp-source.sha256"
  # A concurrent fetch can publish the same pin while this archive extracts.
  mv -nT -- "$stage/$directory" "$destination" || :
  has_source "$destination" "$digest" || fail "cannot publish $destination"
  remove_vendor_archives "$digest" "$filename" "$alternate"
  printf 'Extracted %s\n' "$destination"
}

# RE2, c-ares and grpc-proto use the commit IDs recorded by gRPC v1.86.0.
while read -r digest directory url alternate; do
  fetch_source "$digest" "$directory" "$url" "$alternate"
done <<'ARCHIVES'
f7e05179df39c45434cad433f5783840bb3788ef322976f9138bc6b72b3a107d abseil-cpp-20260817.0 https://github.com/abseil/abseil-cpp/releases/download/20260817.0/abseil-cpp-20260817.0.tar.gz
9f2648fa483e58a6bf848d970ee0ea650ca19ed7769dfa520ed4f7b8d27af1db asio-asio-1-38-2 https://github.com/chriskohlhoff/asio/archive/refs/tags/asio-1-38-2.tar.gz
6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5 googletest-1.18.0 https://github.com/google/googletest/releases/download/v1.18.0/googletest-1.18.0.tar.gz
03d350c8823a82a01612032a564a98d98bf20755d66dbc23107a853c5517cf32 grpc-1.86.0 https://github.com/grpc/grpc/archive/refs/tags/v1.86.0.tar.gz
956d68fbe263eecd774aadc4e8880fdb380526f712745ab4ee1402d251a3b362 llhttp-release-v9.5.0 https://github.com/nodejs/llhttp/archive/refs/tags/release/v9.5.0.tar.gz
0cdd35ecec77919b4b7b245f87fe8d2216e3d62da854eb0838c594ff058042fc nghttp2-1.71.0 https://github.com/nghttp2/nghttp2/releases/download/v1.71.0/nghttp2-1.71.0.tar.gz
809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03 openssl-3.5.10 https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz
d754516f16e6b7ebe8a7bb7584e58660732cfff9e26a06d559153d72ed52467d protobuf-37.0 https://github.com/protocolbuffers/protobuf/releases/download/v37.0/protobuf-37.0.tar.gz
02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584 zlib-1.4 https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.gz zlib-1.4.tar(1).gz
05a1960729d1053f170ba1ac52bd442cd47cdfbb95348f935fa1921439a9b80c re2-0c5616df9c0aaa44c9440d87422012423d91c7d1 https://github.com/google/re2/archive/0c5616df9c0aaa44c9440d87422012423d91c7d1.tar.gz
35a5dea65375c6050695cbea5c670f13f215af13c06b9d3918b99ac7a8ea9fa7 c-ares-bc91829cce983a35ec01f5dbc05465858a3df469 https://github.com/c-ares/c-ares/archive/bc91829cce983a35ec01f5dbc05465858a3df469.tar.gz
6aaa807572edfe307eaddc15161ce684d02d054e3fca36b38993efc85575ddfa grpc-proto-dd549fc4ed04b60b0fdd3866b82ef0a7c87c6e4f https://github.com/grpc/grpc-proto/archive/dd549fc4ed04b60b0fdd3866b82ef0a7c87c6e4f.tar.gz
ARCHIVES
