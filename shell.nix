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
}
