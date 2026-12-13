# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive \
    LANG=C.UTF-8 \
    LC_ALL=C.UTF-8 \
    PIP_DISABLE_PIP_VERSION_CHECK=1

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    git \
    build-essential \
    gcc-14 \
    g++-14 \
    clang-18 \
    clang-format-18 \
    clang-tidy-18 \
    lld-18 \
    cmake \
    ninja-build \
    pkg-config \
    gdb \
    doxygen \
    python3.12 \
    python3.12-dev \
    python3.12-venv \
    python3-pip \
  && rm -rf /var/lib/apt/lists/*

RUN python3.12 -m venv /opt/kshar-venv \
  && /opt/kshar-venv/bin/pip install --no-cache-dir --upgrade pip \
  && /opt/kshar-venv/bin/pip install --no-cache-dir \
    scikit-build-core \
    nanobind \
    numpy \
    pytest \
    ruff \
    mypy \
    jsonschema

ENV PATH="/opt/kshar-venv/bin:${PATH}" \
    CC=/usr/bin/clang-18 \
    CXX=/usr/bin/clang++-18

WORKDIR /workspaces/Kshar
USER ubuntu
