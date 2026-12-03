#!/bin/sh
# PC tests (gcc). Run from nx/se-hub:  sh test/run_tests.sh
set -e
cd "$(dirname "$0")/.."
gcc -std=gnu11 -Wall -Wextra -O1 -fsanitize=undefined -o test/test_hub test/test_hub.c source/catalog.c source/third_party/monocypher.c source/third_party/monocypher-ed25519.c 2>/dev/null || \
gcc -std=gnu11 -Wall -Wextra -O1 -o test/test_hub test/test_hub.c source/catalog.c source/third_party/monocypher.c source/third_party/monocypher-ed25519.c
./test/test_hub
