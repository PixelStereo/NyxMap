#!/usr/bin/env bash
# Only for ephemeral GitHub Ubuntu runners.
set -euo pipefail

if [[ ${GITHUB_ACTIONS:-} != true || ${RUNNER_OS:-} != Linux ]]; then
    echo 'This script only configures GitHub Actions Linux runners.' >&2
    exit 1
fi

# The runner's regional Ubuntu mirror carries both the archive and security
# pockets. Use it directly so APT does not rotate back to the slower public hosts.
# Ubuntu's archive signatures still authenticate the indexes and packages.
ubuntu_mirror=http://us-east-1.ec2.archive.ubuntu.com/ubuntu/
sudo sed -i "s|^URIs:.*|URIs: $ubuntu_mirror|" /etc/apt/sources.list.d/ubuntu.sources

# Sort after the runner's zz-retries file. Let APT move to the next mirror
# promptly and stop before installation if the package indexes cannot refresh.
sudo tee /etc/apt/apt.conf.d/zzzz-nyxmap-ci-network >/dev/null <<'APT'
Acquire::Retries "0";
Acquire::http::Timeout "15";
Acquire::https::Timeout "15";
APT::Update::Error-Mode "any";
APT
