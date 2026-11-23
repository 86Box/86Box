#!/usr/bin/env sh
# SPDX-License-Identifier: GPL-2.0-or-later
# RDV-EVID-000: independent build and CTest runner.
set -eu
here="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cmake -S "$here" -B "$here/build" -DBUILD_TESTING=ON
cmake --build "$here/build" --parallel
ctest --test-dir "$here/build" --output-on-failure
python3 "$here/scripts/verify_evidence.py"
