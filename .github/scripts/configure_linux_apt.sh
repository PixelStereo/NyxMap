#!/usr/bin/env bash
# Only for ephemeral GitHub Ubuntu runners. Keep the image's mirror order:
# public hosts can resolve in DNS while their package downloads stall.
set -euo pipefail

if [[ ${GITHUB_ACTIONS:-} != true || ${RUNNER_OS:-} != Linux ]]; then
    echo 'This script only configures GitHub Actions Linux runners.' >&2
    exit 1
fi

# Sort after the runner's zz-retries file. Let APT move to the next mirror
# promptly and stop before installation if the package indexes cannot refresh.
sudo tee /etc/apt/apt.conf.d/zzzz-nyxmap-ci-network >/dev/null <<'APT'
Acquire::Retries "0";
Acquire::http::Timeout "15";
Acquire::https::Timeout "15";
APT::Update::Error-Mode "any";
APT
