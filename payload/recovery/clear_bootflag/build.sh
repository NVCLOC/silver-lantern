#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
bash payload/recovery/build_common.sh clear_bootflag /tmp/sl-recovery-clear payload/recovery/clear_bootflag/clear.c
