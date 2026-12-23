#!/bin/sh
set -eu

project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
revision=128f3c771c7d50bf4eec19638d480f133469eca8
cd "$project"

if [ ! -d upstream/.git ]; then
    git clone https://github.com/manga-download/hakuneko.git upstream
fi
if [ "$(git -C upstream rev-parse HEAD)" != "$revision" ]; then
    git -C upstream fetch origin "$revision"
    git -C upstream switch --detach "$revision"
fi
npm ci --ignore-scripts --no-audit --no-fund
