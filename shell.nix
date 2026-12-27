{ pkgs ? import <nixpkgs> {} }:

pkgs.mkShell.override {
  stdenv = pkgs.llvmPackages_23.stdenv;
} {
  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
    pkgs.mold
    pkgs.llvmPackages_23.clang-tools
  ];

  # test_webgpu runs on it
  buildInputs = [
    pkgs.wgpu-native
  ];

  # wgpu-native loads Vulkan as it runs, and test_webgpu libX11
  LD_LIBRARY_PATH = pkgs.lib.makeLibraryPath [
    pkgs.vulkan-loader
    pkgs.libx11
  ];
}
