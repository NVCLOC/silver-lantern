#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
bash payload/recovery/build_common.sh disarm_marker /tmp/sl-recovery-disarm payload/recovery/disarm_marker/disarm.c
