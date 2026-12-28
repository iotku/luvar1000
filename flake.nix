{
  description = "Development shell: native build, Wine tests, and Windows cross-build of the component worker";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";

  outputs = { self, nixpkgs }:
    let
      # The worker builds on both, but only x86_64 can run it under Wine.
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      devShells = forAll (pkgs:
        let
          inherit (pkgs) lib stdenv llvmPackages;
        in
        {
          default = pkgs.mkShell {
            packages = [
              pkgs.cmake
              pkgs.ninja
              pkgs.ccache
              pkgs.mold
              pkgs.pkg-config
              pkgs.ffmpeg
              pkgs.alsa-lib
              pkgs.soxr
              pkgs.sqlite
              pkgs.taglib
              pkgs.zlib
              pkgs.pipewire
              pkgs.libjack2
              pkgs.dbus
              pkgs.systemdLibs # dbus-1.pc refers to it
              pkgs.qt6.qtbase
              pkgs.quickjs
              pkgs.python3
              pkgs.openssl # certificates for a test
              pkgs.xwin
              llvmPackages.lld
              llvmPackages.llvm
            ]
            ++ lib.optionals (stdenv.hostPlatform.system == "x86_64-linux") [
              pkgs.wineWow64Packages.stable
              pkgs.xvfb-run
              pkgs.xdotool
            ];

            # Lets ALSA's "default" device reach the sound server.
            ALSA_PLUGIN_DIR = "${pkgs.symlinkJoin {
              name = "alsa-plugins-joined";
              paths = [ pkgs.pipewire pkgs.alsa-plugins ];
            }}/lib/alsa-lib";

            QT_PLUGIN_PATH = lib.concatMapStringsSep ":" (p: "${p}/${pkgs.qt6.qtbase.qtPluginPrefix}") [ pkgs.qt6.qtbase pkgs.qt6.qtwayland ];

            # Not in packages: the unwrapped clang must not shadow the native compiler.
            CLANG_CL = "${llvmPackages.clang-unwrapped}/bin/clang-cl";
            CLANG_CL_RESOURCE_DIR = "${lib.getLib llvmPackages.clang-unwrapped}/lib/clang/${lib.versions.major llvmPackages.clang-unwrapped.version}";
          };
        });
    };
}
