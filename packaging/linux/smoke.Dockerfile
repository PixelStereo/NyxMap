ARG UBUNTU_VERSION=26.04
FROM ubuntu:${UBUNTU_VERSION}
# Only a test harness and the host graphics/display stack. No application libraries.
# Use the same regional archive and security mirror as the GitHub runner.
# APT verifies Ubuntu's signed package indexes.
RUN sed -i 's|^URIs:.*|URIs: http://us-east-1.ec2.archive.ubuntu.com/ubuntu/|' /etc/apt/sources.list.d/ubuntu.sources \
    && printf 'Acquire::Retries "0";\nAcquire::http::Timeout "15";\n' \
        > /etc/apt/apt.conf.d/80nyxmap-ci-build \
    && { attempt=1; until apt-get -o APT::Update::Error-Mode=any update \
      && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    python3 xvfb xauth mesa-vulkan-drivers libvulkan1 libglx-mesa0 libegl1 libegl-mesa0 libgles2 libopengl0 \
      ; do \
        if [ "$attempt" -ge 3 ]; then exit 100; fi; \
        echo "APT failed; refreshing package indexes (attempt $((attempt + 1))/3)" >&2; \
        rm -rf /var/lib/apt/lists/*; sleep "$((attempt * 5))"; attempt=$((attempt + 1)); \
      done; } \
    && rm -rf /var/lib/apt/lists/* && rm /etc/apt/apt.conf.d/80nyxmap-ci-build
RUN useradd --create-home nyxmap
USER nyxmap
ENV PYTHONUNBUFFERED=1
WORKDIR /tmp
