#  Copyright (c) 2026. Giulio Cocconi
#
#  This program is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 3 of the License, or
#  (at your option) any later version.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program.  If not, see <http://www.gnu.org/licenses/>.
{ pkgs, sislPackage, preCommitCheck, coderabbit, libraries, nativeInputs }:
let
  lightCIPackages = with pkgs; [
    (python3.withPackages (pp: with pp; [ pygithub ]))
    git-cliff
  ];

  devPackages = with pkgs; [
    vulkan-headers
    libxkbcommon.dev
    clang-tools
    doxygen
    coderabbit
    gdb
    ddd
    opencode
    codex
    graphviz
    svgo
  ] ++ lightCIPackages;

  bun = pkgs.buildPackages.bun;
in
{
  lightCI = pkgs.mkShell {
    name = "SILICON-light-CI";
    packages = lightCIPackages;
  };

  default = pkgs.mkShell {
    name = "SILICON-dev";
    packages = devPackages ++ libraries ++ nativeInputs ++ [ sislPackage ] ++ preCommitCheck.enabledPackages;
    inherit (preCommitCheck) shellHook;
    hardeningDisable = [ "all" ];
    NIX_LANG_CPP = "TRUE";
  };

  clang = (pkgs.mkShell.override { stdenv = pkgs.llvmPackages_20.libcxxStdenv; }) {
    name = "SILICON-dev-clang";
    packages = devPackages ++ libraries ++ nativeInputs ++ [ pkgs.range-v3 sislPackage ] ++ preCommitCheck.enabledPackages;
    inherit (preCommitCheck) shellHook;
    hardeningDisable = [ "all" ];
  };

  docs = pkgs.mkShell {
    name = "SILICON-docs-CI";
    packages = [ pkgs.python3 pkgs.doxygen pkgs.graphviz ];
  };

  webpage = pkgs.mkShell {
    name = "SILICON-webpage-dev";
    packages = [ bun pkgs.python3 ];
  };

  webpageDocs = pkgs.mkShell {
    name = "SILICON-webpage-docs";
    packages = [ bun pkgs.doxygen pkgs.graphviz pkgs.opencode sislPackage ]
      ++ libraries ++ nativeInputs ++ preCommitCheck.enabledPackages;
    inherit (preCommitCheck) shellHook;
    hardeningDisable = [ "fortify" ];
  };
} // pkgs.lib.optionalAttrs (pkgs.stdenv.hostPlatform.system == "x86_64-linux") {
  # The downloaded emsdk expects a conventional Linux loader.
  wasm = (pkgs.buildFHSEnv {
    name = "SILICON-wasm";
    targetPkgs = p: with p; [
      bashInteractive
      cmake
      ninja
      gcc
      gnumake
      pkg-config
      git
      curl
      wget
      python3
      perl
      autoconf
      autoconf-archive
      automake
      gnum4
      libtool
      jq
      zip
      unzip
      p7zip
      zlib
      stdenv.cc.cc.lib
      glib
      dbus
      fontconfig
      freetype
      libGL
      libx11
      libxkbcommon
    ];
    multiArch = false;
    extraOutputsToInstall = [ "dev" ];
    profile = ''
      # Do not let a previously entered native Qt shell select host libraries.
      unset CMAKE_PREFIX_PATH QT_HOST_PATH QTDIR QT_PLUGIN_PATH QML2_IMPORT_PATH
    '';
    runScript = "bash";
  }).env;
}
