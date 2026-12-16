#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
output=dist/tools/svg-normalizer
mkdir -p "$output"
bun build svg-normalizer.js --target=browser --minify --outfile "$output/main.js"
cp ../tools/svg/editor.html "$output/index.html"
cp ../tools/svg/editor.css ../resources/app/icons/silicon-icon.svg "$output/"
