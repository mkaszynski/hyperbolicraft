{
  description = "Hyperbolicraft desktop game";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-25.11";

  outputs =
    { self, nixpkgs }:
    let
      eachLinux = nixpkgs.lib.genAttrs [
        "x86_64-linux"
        "aarch64-linux"
      ];
    in
    {
      packages = eachLinux (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          game = pkgs.callPackage ./package.nix { };
        in
        {
          default = game;
          hyperbolicraft = game;
        }
      );
      checks = eachLinux (system: {
        inherit (self.packages.${system}) hyperbolicraft;
      });
    };
}
