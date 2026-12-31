#!/bin/bash
# Run the plugin ABI validation binary with an isolated plugin directory that
# contains only the test fixtures built in this directory.
set -e
here=$(pwd)
PARTCLONE_PLUGIN_DIR="$here/.libs" exec "$here/ptc-plugin-test"
