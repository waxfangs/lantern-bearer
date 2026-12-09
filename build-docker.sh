#!/bin/sh
# Builds the Brick (ARM64) version inside Docker.
# Ubuntu 20.04 keeps the system library requirements old, so the same file
# runs on the stock TrimUI OS (Brick Pro) and on Knulli (original Brick).
set -e
cd "$(dirname "$0")"
docker run --rm --platform linux/arm64 -v "$PWD":/src -w /src ubuntu:20.04 \
  sh -c "export DEBIAN_FRONTEND=noninteractive && apt-get update -qq && apt-get install -y -qq gcc make libsdl2-dev >/dev/null && make clean dist"
echo
echo "Done: dist/"
