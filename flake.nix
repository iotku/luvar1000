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
              pkgs.python3
              pkgs.xwin
              llvmPackages.lld
              llvmPackages.llvm
            ]
            ++ lib.optionals (stdenv.hostPlatform.system == "x86_64-linux") [
              pkgs.wineWow64Packages.stable
              pkgs.xvfb-run
              pkgs.xdotool
            ];

            # Not in packages: the unwrapped clang must not shadow the native compiler.
            CLANG_CL = "${llvmPackages.clang-unwrapped}/bin/clang-cl";
            CLANG_CL_RESOURCE_DIR = "${lib.getLib llvmPackages.clang-unwrapped}/lib/clang/${lib.versions.major llvmPackages.clang-unwrapped.version}";
          };
        });
    };
}
