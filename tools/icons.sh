#!/bin/bash
set -eu
tool=${AIRICON:-$HOME/.codex/skills/airos-icons/scripts/airicon.py}
python3 "$tool" build icons/*.svg --header src/IconData.h
python3 "$tool" build assets/airmesh.svg --rdef assets/Icon.rdef --hvif assets/
