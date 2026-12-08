#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
bash payload/recovery/build_common.sh repair_ramexec /tmp/sl-recovery-repair payload/recovery/repair_ramexec/repair.c
