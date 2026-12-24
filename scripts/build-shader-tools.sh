#!/bin/sh
# Builds the shader compilers (DXC and spirv-cross) into build/tools. Only
# needed after changing shaders/: the compiled results are in the repo.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/tools
cd build/tools
[ -d dxc-src ] || git clone -q --depth 1 --branch v1.10.2611 --recurse-submodules --shallow-submodules \
    https://github.com/microsoft/DirectXShaderCompiler.git dxc-src
cmake -S dxc-src -B dxc-build -C dxc-src/cmake/caches/PredefinedParams.cmake -DCMAKE_BUILD_TYPE=Release \
    -DLLVM_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF -DSPIRV_BUILD_TESTS=OFF \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build dxc-build --target dxc -j 8
[ -d spvc-src ] || git clone -q --depth 1 --branch vulkan-sdk-1.4.370.0 \
    https://github.com/KhronosGroup/SPIRV-Cross.git spvc-src
cmake -S spvc-src -B spvc-build -DCMAKE_BUILD_TYPE=Release -DSPIRV_CROSS_ENABLE_TESTS=OFF
cmake --build spvc-build --target spirv-cross -j 8
