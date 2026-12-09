#!/usr/bin/env bash
# 构建目录缓存服务端（C HTTP + SQLite，链接修复后的 src/dentcache.c）。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/acceptance/build"
mkdir -p "$OUT"

CC="${CC:-gcc}"
"$CC" -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter \
  -D_POSIX_C_SOURCE=200809L \
  -I"$ROOT/include" -I"$ROOT/server" \
  "$ROOT/server/dentcache_server.c" \
  "$ROOT/server/dentdb.c" \
  "$ROOT/src/dentcache.c" \
  -lsqlite3 -lpthread \
  -o "$OUT/dentcache_server"

echo "built $OUT/dentcache_server"
