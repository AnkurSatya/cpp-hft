# C++ dev container for cpp-hft.
# Contains the toolchain only. The source is mounted at /workspace and built inside.
# Used by .devcontainer/devcontainer.json.
# Ubuntu 26.04 ships CMake 4.2 (CMakeLists.txt requires 3.28 or newer).
FROM ubuntu:26.04

ARG DEBIAN_FRONTEND=noninteractive

# build-essential: g++ 15 with C++20 support
# cmake, ninja-build: build system
# git, ca-certificates: FetchContent clones google/benchmark over HTTPS
# libpfm4-dev: perf counter support (BENCHMARK_ENABLE_LIBPFM=ON)
# gdb: debugger
# clangd: C++ language server, so completion uses the container's headers
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        cmake \
        ninja-build \
        git \
        ca-certificates \
        libpfm4-dev \
        gdb \
        clangd \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace

CMD ["bash"]
